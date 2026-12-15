/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCLEFTBEHINDRULES_H
#define _PLAYERBOT_DCLEFTBEHINDRULES_H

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

    // How far the leader walks towards the member: to kGateMarginYd inside the gate, at most kWalkBackStepYd.
    inline float WalkBackYards(float distToTank, float gateSpread)
    {
        float const need = distToTank - (gateSpread - kGateMarginYd);
        if (distToTank <= gateSpread || need <= 0.0f)
            return 0.0f;
        return need < kWalkBackStepYd ? need : kWalkBackStepYd;
    }
}

#endif  // _PLAYERBOT_DCLEFTBEHINDRULES_H
