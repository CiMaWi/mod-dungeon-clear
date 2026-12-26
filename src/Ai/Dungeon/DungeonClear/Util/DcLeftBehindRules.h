/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCLEFTBEHINDRULES_H
#define _PLAYERBOT_DCLEFTBEHINDRULES_H

#include <algorithm>
#include <cstdint>

// A MEMBER LEFT BEHIND (dungeons WD20, WD2b cause 2). The live shape (WD20-i, three of four parties at one section):
// a follower held at the scout lag, faced a creature of the next pack by an attack and then wrote no line at all; it
// stood idle (no movement generator, not moving, out of combat) 51-69 yd behind a tank whose advance yielded on the
// spread gate. Neither moved until the stranded recovery's bound (2 x 60 s) teleported the member. This rule ends that
// deadlock before the bound, by the member's own walk first and by the party walking back to it second; the recovery
// stays the last resort and is counted, never added (WD.18).
//
// Game-free: the leader's glue (it owns the wait, DcPartyState's gate) snapshots each member and keeps the clocks;
// pinned by tests/dc-left-behind-rules-selftest.cpp.
namespace DcLeftBehindRules
{
    // An idle stray past this long has its follow resumed (the stale target it holds dropped, its follow re-issued).
    inline constexpr uint32_t kResumeMs = 5000;
    // Past this long the party walks back: the leader steps towards the member and the gate measures again.
    inline constexpr uint32_t kWalkBackMs = 15000;
    // The time between two steps (one step's walk and the gate's new reading).
    inline constexpr uint32_t kWalkBackGapMs = 5000;
    // Steps per stretch; past them the stranded recovery's bound ends the wait.
    inline constexpr uint32_t kMaxWalkBacks = 4;
    // One step's length at most, so the party gives up little of the ground it cleared.
    inline constexpr float kWalkBackStepYd = 20.0f;
    // A step that can close the gap ends this far inside the gate, so jitter does not leave the member on its edge.
    inline constexpr float kGateMarginYd = 3.0f;

    // A MEMBER AT ITS MEAL IS NOT WALKED AWAY FROM (dungeons-4 WJ7c's review). It cannot follow, so the leader stops
    // this far inside the gate until it has eaten: a glide halts some yards after the gate closes.
    inline constexpr float kMealMarginYd = 5.0f;

    // The spread the leader keeps to one member. Measured from a camp, his own walk changes nothing: the plain gate.
    inline float GateFor(float maxSpread, bool atMeal, bool fromCamp)
    {
        return atMeal && !fromCamp ? std::max(maxSpread - kMealMarginYd, maxSpread * 0.5f) : maxSpread;
    }

    // One member as the leader reads it. distToTank: the same 3D distance the gate measures; gateSpread: the spread
    // the leader enforces (DcPartyState::GetSpreadGate, tank-anchored).
    struct Stray
    {
        float distToTank = 0.0f;
        float gateSpread = 25.0f;
        bool moving = false;
        bool inCombat = false;
        uint32_t idleMs = 0;                       // since the idle clock armed (NextIdleSince)
        uint32_t walkBacks = 0;                    // steps taken in this stretch
        uint32_t sinceWalkBackMs = UINT32_MAX;     // since the last step
    };

    enum class Act : uint8_t
    {
        None,
        ResumeFollow,  // the member's own follow, re-issued
        WalkBack,      // the leader steps towards the member (WalkBackYards)
    };

    inline bool Outside(Stray const& s)
    {
        return s.distToTank > s.gateSpread;
    }

    // The idle clock, one tick on: 0 while the member is not an idle stray or the anchor fights, else the first tick of
    // this stretch (kept), never 0 once armed.
    inline uint32_t NextIdleSince(uint32_t sinceMs, bool idleOutside, bool anchorEngaged, uint32_t nowMs)
    {
        if (!idleOutside || anchorEngaged)
            return 0;
        if (sinceMs != 0)
            return sinceMs;
        return nowMs ? nowMs : 1;
    }

    inline Act Decide(Stray const& s, bool anchorEngaged)
    {
        if (anchorEngaged || !Outside(s) || s.moving || s.inCombat)
            return Act::None;
        if (s.idleMs >= kWalkBackMs)
        {
            if (s.walkBacks >= kMaxWalkBacks)
                return Act::None;
            if (s.walkBacks > 0 && s.sinceWalkBackMs < kWalkBackGapMs)
                return Act::None;
            return Act::WalkBack;
        }
        if (s.idleMs >= kResumeMs)
            return Act::ResumeFollow;
        return Act::None;
    }

    // WHAT KEEPS AN IDLE MEMBER'S OWN WALK FROM RUNNING, ended by the resume. Each stale state is a latch that only the
    // member's own progress would clear, and the member makes none:
    // - an attack on a creature nobody fights (WD20-ii run 1): its combat engine holds a target out of combat, and DC's
    //   follow lives in the non-combat engine;
    // - a camp recall stood down as a runaway (WD20-ii run 4, ws-47-2-r2): a chase carried the member more than
    //   DC_CAMP_RECALL_RUNAWAY past the closest point of its walk to the camp slot, the latch held it where it stood,
    //   and the camp hold keeps the tank follow off; it stood 26 yd from the camp (gate 25) until the bound. The latch
    //   clears only when the member parks or the camp moves.
    // The resume ends each as the member's own code would on a fresh start: the attack as stock `drop target` does, the
    // latch as a new recall does (its distances measured again). A member in combat keeps both: its fight is not stale.
    struct Member
    {
        bool inCombat = false;
        bool combatEngine = false;     // its AI runs the combat engine
        bool hasVictim = false;        // it still attacks a unit
        bool recallStoodDown = false;  // its camp recall's runaway latch (DcPullContext::campHoldRunaway)
    };

    struct Stale
    {
        bool attack = false;
        bool recall = false;

        bool Any() const { return attack || recall; }
    };

    inline Stale StaleOf(Member const& m)
    {
        Stale s;
        if (m.inCombat)
            return s;
        s.attack = m.combatEngine || m.hasVictim;
        s.recall = m.recallStoodDown;
        return s;
    }

    // How far the leader walks towards the member: to kGateMarginYd inside the gate, at most kWalkBackStepYd.
    inline float WalkBackYards(float distToTank, float gateSpread)
    {
        float const need = distToTank - (gateSpread - kGateMarginYd);
        if (distToTank <= gateSpread || need <= 0.0f)
            return 0.0f;
        return need < kWalkBackStepYd ? need : kWalkBackStepYd;
    }

    // One stretch of the leader's wait on one member (the farthest outside the gate), kept on the run's state by the
    // glue (Util/DcLeftBehind.cpp). member: its raw guid, 0 = no stretch.
    struct Stretch
    {
        uint64_t member = 0;
        uint32_t startMs = 0;      // the stretch's first tick
        uint32_t seenMs = 0;       // the wait's last tick (the advance yields on the gate)
        uint32_t idleSinceMs = 0;  // NextIdleSince
        uint32_t walkBacks = 0;
        uint32_t stepMs = 0;       // the last step's start (0: none)
        bool resumed = false;      // the member's follow was resumed in this stretch
    };

    // A stretch whose wait was not seen for this long ended out of the leader's sight (a fight, another yield): it is
    // dropped without a row; the next wait starts afresh.
    inline constexpr uint32_t kStaleMs = 10000;

    // How a stretch's wait ended, for the run owner's `left behind <how>` row (the night count): the member walked in
    // after its follow was resumed; it came in after the party walked back; the recovery's bound teleported it.
    enum class End : uint8_t
    {
        Resumed,
        WalkedBack,
        Bound,
    };

    inline char const* EndWord(End end)
    {
        switch (end)
        {
            case End::Resumed:
                return "left behind resumed";
            case End::WalkedBack:
                return "left behind walked_back";
            default:
                return "left behind bound";
        }
    }

    // A stretch that ended with the member inside the gate writes a row only when the rule acted in it (a wait the
    // member's own walk ended unaided is the ordinary column, not a member left behind).
    inline bool RowDue(Stretch const& s)
    {
        return s.member != 0 && (s.resumed || s.walkBacks > 0);
    }

    inline End EndOf(Stretch const& s)
    {
        return s.walkBacks > 0 ? End::WalkedBack : End::Resumed;
    }

    // Is the leader's last step still under way (the advance rides it instead of stopping the leader)?
    inline bool StepInFlight(Stretch const& s, bool leaderMoving, uint32_t nowMs)
    {
        return leaderMoving && s.stepMs != 0 && nowMs - s.stepMs < kWalkBackGapMs;
    }
}

#endif  // _PLAYERBOT_DCLEFTBEHINDRULES_H
