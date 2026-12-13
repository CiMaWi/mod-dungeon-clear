/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCRUNROWRULES_H
#define _PLAYERBOT_DCRUNROWRULES_H

#include <cstdint>

#include "Ai/Dungeon/DungeonClear/Util/DcRezDecision.h"

// The game-free half of the run's DungeonRun rows (the world log's `DungeonRun` type, written through
// mod-playerbots' EventLog::DungeonRun; hub `.claude/docs/world-log.md`): which word a run's end writes, which kind a
// wipe names, the run's minutes and a boss row's index. The writers (DcOnAction, DisableDungeonClear, the death
// funnel, the encounter hook) only gather the facts; the words are decided here, pinned by
// tests/dc-run-rows-selftest.cpp.
namespace DcRunRowRules
{
    // How a DisableDungeonClear call ends the run. None: the run is not over (it moved to another tank of the
    // party, which carries it on), so no end row.
    enum class End : uint8_t
    {
        None,
        Done,       // every boss of the run's roster is down
        Failed,     // a death the run could not recover from, or a scripted event lost
        WipedOut,   // the whole party died
        Abandoned,  // `dc off`, the party left the dungeon, a harness teardown
    };

    // The end row's word, nullptr for End::None (no row).
    inline char const* EndWord(End end)
    {
        switch (end)
        {
            case End::Done:
                return "end done";
            case End::Failed:
                return "end failed";
            case End::WipedOut:
                return "end wiped_out";
            case End::Abandoned:
                return "end abandoned";
            default:
                return nullptr;
        }
    }

    // The death funnel's end: a wipe ends the run wiped out, every other death it gives up on fails it.
    inline End EndOfDeath(DcRezDecision::Reason reason)
    {
        return reason == DcRezDecision::Reason::Wipe ? End::WipedOut : End::Failed;
    }

    // The wipe row's word for the death funnel's reason: the whole party (all), nobody alive who can resurrect
    // (no_rezzer), the resurrection clock ran out (rez_timeout), any other death the run stops on (death).
    inline char const* WipeWord(DcRezDecision::Reason reason)
    {
        switch (reason)
        {
            case DcRezDecision::Reason::Wipe:
                return "wipe all";
            case DcRezDecision::Reason::NoRezzer:
            case DcRezDecision::Reason::NoRezzerInFight:
                return "wipe no_rezzer";
            case DcRezDecision::Reason::TimedOut:
                return "wipe rez_timeout";
            default:
                return "wipe death";
        }
    }

    // A run's whole minutes, rounded, from its start stamp to now (getMSTime values; the difference wraps like
    // getMSTimeDiff). 0 when the start is unknown (stamp 0).
    inline uint32_t Minutes(uint32_t startMs, uint32_t nowMs)
    {
        if (startMs == 0)
            return 0;
        uint32_t const elapsed = nowMs - startMs;
        return static_cast<uint32_t>((static_cast<uint64_t>(elapsed) + 30000u) / 60000u);
    }

    // A boss row's index: the bosses of the run's part of the instance that are down (the bits of the instance's
    // completed-encounter mask, within the run wing's mask when it has one), at most the roster's size when known.
    inline uint32_t BossIndex(uint32_t completedMask, uint32_t wingMask, uint32_t rosterSize)
    {
        uint32_t mask = wingMask ? (completedMask & wingMask) : completedMask;
        uint32_t down = 0;
        for (; mask; mask &= mask - 1)
            ++down;
        return (rosterSize && down > rosterSize) ? rosterSize : down;
    }
}

#endif
