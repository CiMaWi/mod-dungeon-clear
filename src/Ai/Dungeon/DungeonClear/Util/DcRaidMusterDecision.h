/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCRAIDMUSTERDECISION_H
#define _PLAYERBOT_DCRAIDMUSTERDECISION_H

#include <cstdint>

// Pure decision kernel for the RAID pre-boss muster — the full-stop between
// "approach finished" and "engage" that Plan C of the raid-support program
// specifies: stage the raid at the standoff, top everyone off to full, run a
// ForceRebuff round (group buffs, in a `buffs=1` test run the simulated ones too), and
// only then release the pull. Trash flow runs on quorum; THIS gate is strict —
// every boss opens with everyone staged and topped, or with a logged timeout.
//
// The kernel is the phase machine only; the glue (DungeonClearEngageBossAction)
// owns the snapshots (staged/topped/rebuff-pending walks), the clocks in
// DcRunState (musterPhase / musterPhaseSinceMs / musterBossEntry /
// musterArmedMs / musterRebuffIssuedMs), the rebuff drive (ForceRebuffState::
// Begin on every member) and the announcements. Wait-at-Boss, when enabled,
// sits AFTER this gate — the human gets a raid that is already staged and
// buffed.
//
// Each phase has a time of its own, and none eats another's: waiting for the members to arrive (gatherTimeoutMs, from
// the tick the muster armed), topping off (restTimeoutMs, from the tick the last one was in range) and the rebuff
// round (rebuffTimeoutMs). A muster must never deadlock a run on a bot that cannot come, cannot eat or cannot land a
// buff, so on expiry it goes on with what it has and says so. One clock over all of them (until WPE48's second fix)
// let a member held up on the way spend the raid's rest and buffs. A rebuff window still open at the release is
// closed (verdict.cancelRebuff): buffing must not bleed into the pull.
namespace DcRaidMusterDecision
{
    enum class Phase : std::uint8_t
    {
        Idle = 0,   // no muster armed (not a raid boss engage)
        Gathering,  // members still on their way in; those here already rest
        Resting,    // all here (or their time is up): topping off
        Rebuffing,  // ForceRebuff round running
        Ready,      // gate passed — release the pull
    };

    struct Inputs
    {
        bool          staged = false;      // every living member inside the muster spread
        bool          topped = false;      // bots at the full bars, humans at their margin
        bool          rebuffDone = false;  // rebuff round issued and no member still pending
        std::uint32_t nowMs = 0;
        std::uint32_t phaseSinceMs = 0;    // DcRunState::musterPhaseSinceMs (0 = fresh)
        std::uint32_t armedSinceMs = 0;    // DcRunState::musterArmedMs (0 = fresh)
        std::uint32_t gatherTimeoutMs = 0; // bound on Gathering, from armedSinceMs (0 = none)
        std::uint32_t restTimeoutMs = 0;   // bound on Resting (0 = none)
        std::uint32_t rebuffTimeoutMs = 0; // bound on Rebuffing (0 = none)
    };

    struct Verdict
    {
        Phase phase = Phase::Idle;   // the (possibly advanced) phase to store
        bool  hold = false;          // engage must not fire this tick
        bool  beginRebuff = false;   // glue should issue the rebuff round NOW
        bool  cancelRebuff = false;  // glue should CLOSE every open rebuff window NOW
        bool  timedOut = false;      // this advance was a timeout, not success
    };

    inline bool Expired(std::uint32_t nowMs, std::uint32_t sinceMs, std::uint32_t budgetMs)
    {
        return budgetMs != 0 && sinceMs != 0 && nowMs - sinceMs >= budgetMs;
    }

    inline bool TimedOut(Inputs const& in, std::uint32_t budgetMs)
    {
        return Expired(in.nowMs, in.phaseSinceMs, budgetMs);
    }

    // Why a raid was released short of "staged, topped and buffed", as the `DungeonRun mustered` row names it.
    inline char const* ReleaseWord(bool staged, bool restShort, bool rebuffShort)
    {
        return !staged ? "mustered short missing"
               : rebuffShort ? "mustered short rebuff"
               : restShort   ? "mustered short rest"
                             : "mustered";
    }

    // The muster stored in DcRunState (phase, fought, boss) of `boss` began, released or not, and no fight ended it
    inline bool Stands(std::uint8_t phase, bool fought, std::uint32_t musterBoss, std::uint32_t boss)
    {
        return phase != static_cast<std::uint8_t>(Phase::Idle) && !fought && musterBoss == boss;
    }

    // The muster stored in DcRunState (phase, fought, boss) released the pull of `boss`, and it still holds: a fight
    // since then asks for a new one.
    inline bool Released(std::uint8_t phase, bool fought, std::uint32_t musterBoss, std::uint32_t boss)
    {
        return phase == static_cast<std::uint8_t>(Phase::Ready) && !fought && musterBoss == boss;
    }

    // One evaluation. The glue calls this only while a raid BOSS engage is
    // imminent (raid map, next anchor is a boss, boss resolved); Idle therefore
    // arms straight into Gathering.
    inline Verdict Decide(Phase current, Inputs const& in)
    {
        Verdict v;

        switch (current)
        {
            case Phase::Idle:
                v.phase = Phase::Gathering;
                v.hold = true;
                return v;

            case Phase::Gathering:
            case Phase::Resting:
                v.hold = true;
                if (!in.staged && !Expired(in.nowMs, in.armedSinceMs, in.gatherTimeoutMs))
                    v.phase = Phase::Gathering;
                else if (in.topped)
                {
                    v.phase = Phase::Rebuffing;
                    v.beginRebuff = true;
                }
                else if (current == Phase::Resting && TimedOut(in, in.restTimeoutMs))
                {
                    v.phase = Phase::Rebuffing;
                    v.beginRebuff = true;
                    v.timedOut = true;
                }
                else
                    v.phase = Phase::Resting;  // its clock starts here
                return v;

            case Phase::Rebuffing:
                if (in.rebuffDone)
                    v.phase = Phase::Ready;
                else if (TimedOut(in, in.rebuffTimeoutMs))
                {
                    v.phase = Phase::Ready;
                    v.cancelRebuff = true;  // a window still open: close it, pull
                    v.timedOut = true;
                }
                else
                {
                    v.phase = Phase::Rebuffing;
                    v.hold = true;
                    return v;
                }
                // Fresh Ready releases this same tick — the gate below reads it.
                v.hold = false;
                return v;

            case Phase::Ready:
            default:
                v.phase = Phase::Ready;
                v.hold = false;
                return v;
        }
    }
}

#endif  // _PLAYERBOT_DCRAIDMUSTERDECISION_H
