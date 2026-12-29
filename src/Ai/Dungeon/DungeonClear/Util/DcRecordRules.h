/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DUNGEONCLEAR_DCRECORDRULES_H
#define _DUNGEONCLEAR_DCRECORDRULES_H

#include <atomic>
#include <cstdint>
#include <utility>

#include "Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"

// How a run and its driver's name move between the two halves of an instance's record (Util/DcRecord.h, consolidation-5
// CN27c2). `Run` is DcRunState, or the selftest's stand-in (tests/dc-wipe-rules-selftest.cpp). The caller holds the
// record's lock wherever a function takes the away half.
namespace DcRecordRules
{
    // What a driver outside knows of its run, noted as it leaves: it is on another map's thread than the run
    struct Facts
    {
        bool enabled = false;
        bool holds = false;  // the hold after a wipe is on
        uint32_t startMs = 0;
        uint32_t runMap = 0;
        uint32_t runInstance = 0;
        DcRunRowRules::Fight fight;
    };

    struct AwayHalf
    {
        DcWipeRules::AwayRecord record;

        // The driver's GUID counter, 0: none. Written under the lock, read without it
        std::atomic<uint32_t> driver{0};
        Facts facts;

        // A message for the run from its driver outside: rest until the party is back. Read by the next look at the
        // run (Deliver). That the run is over needs no message of its own: the driver's name goes
        std::atomic<bool> mail{false};
        uint32_t holdPoint = 0;
        uint32_t holdSinceMs = 0;
    };

    template <class Run>
    Facts FactsOf(Run const& run)
    {
        return Facts{run.enabled, run.wipeHold.active, run.startMs, run.runMap, run.runInstance, run.fight};
    }

    // The bot begins to drive the instance's run: the state it holds itself becomes the run's. Another driver's name
    // goes, and with it whatever its run had left here
    template <class Run>
    void Drives(Run& run, AwayHalf& away, uint32_t bot, Run& own)
    {
        run = std::move(own);
        own = Run{};
        away.facts = Facts{};
        away.mail = false;
        away.driver = bot;
    }

    // The driver leaves the instance, dead or alive: the run stays. What a run's end would leave with the bot
    // (Run::Kept) goes with it, since its end may come outside
    template <class Run>
    void DriverLeaves(Run const& run, AwayHalf& away, Run& own)
    {
        away.facts = FactsOf(run);
        own = run.Kept();
    }

    // The run rests until the party is back, said by its driver outside
    inline void HoldFromOutside(AwayHalf& away, uint32_t point, uint32_t sinceMs)
    {
        away.facts.holds = true;
        away.holdPoint = point;
        away.holdSinceMs = sinceMs;
        away.mail = true;
    }

    template <class Run>
    void Deliver(Run& run, AwayHalf& away)
    {
        if (away.mail)
            run.BeginWipeHold(away.holdPoint, away.holdSinceMs, false);
        away.mail = false;
    }

    // The run ends with its driver inside: the bot keeps what a run's end leaves (Run::Reset)
    template <class Run>
    Facts EndInside(Run& run, AwayHalf& away, Run& own)
    {
        Facts const facts = FactsOf(run);
        run.Reset();
        own = std::move(run);
        run = Run{};
        away.facts = Facts{};
        away.mail = false;
        away.driver = 0;
        return facts;
    }

    // The same with its driver outside: the run left here is nobody's, and the next driver's replaces it
    inline Facts EndOutside(AwayHalf& away)
    {
        Facts const facts = away.facts;
        away.facts = Facts{};
        away.mail = false;
        away.driver = 0;
        return facts;
    }
}

#endif
