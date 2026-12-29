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

        // The run ended with its driver outside: what is left of it inside is nobody's (EndOutside), until the next
        // driver begins one
        bool ended = false;
        bool left = false;     // because the driver left the instance (DcWipeRules::OwnerLeft has that case)
        uint32_t endedMs = 0;  // getMSTime()
    };

    // What the record says of a driver that does not stand on the instance's map
    enum class Driver : uint8_t
    {
        Missing,  // nothing: no run, or it went without a way back (logged out alive)
        Coming,
        Gone,
    };

    struct Absent
    {
        Driver is = Driver::Missing;
        bool left = false;
        uint32_t goneMs = 0;  // Gone: getMSTime() since when, 0: just now
    };

    // `group`: the asker's
    inline Absent LookForDriver(AwayHalf const& away, uint32_t group, uint32_t nowMs, uint32_t recoveryMs)
    {
        if (away.ended)
            return {Driver::Gone, away.left, away.endedMs};
        if (!group || away.record.group != group)
            return {};
        if (away.record.over)
            return {Driver::Gone, false, 0};
        for (DcWipeRules::AwayRow const& row : away.record.rows)
        {
            if (!row.owner || row.state == DcWipeRules::Away::Back)
                continue;
            if (row.state == DcWipeRules::Away::GaveUp)
                return {Driver::Gone, false, 0};
            if (row.state == DcWipeRules::Away::WalksIn || DcWipeRules::StillOnItsWay(row, nowMs, recoveryMs))
                return {Driver::Coming, false, 0};
            return {Driver::Gone, false, row.sinceMs + recoveryMs};
        }
        return {};
    }

    // A member that has stood inside since `insideMs` has lost its run's driver: it was there when the driver was given
    // up. Whoever comes in later is not sent out by an old end
    inline bool LostDriver(Absent const& driver, uint32_t insideMs)
    {
        return driver.is == Driver::Gone && !driver.left &&
               (!driver.goneMs || static_cast<int32_t>(driver.goneMs - insideMs) >= 0);
    }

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
        away.ended = away.left = false;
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

    // The driver's name goes (its bot logs out, or drives elsewhere) without an end of the run: the members wait
    // for its way back to run out
    inline Facts Vanishes(AwayHalf& away)
    {
        Facts const facts = away.facts;
        away.facts = Facts{};
        away.mail = false;
        away.driver = 0;
        return facts;
    }

    // The run ends with its driver outside: the run left here is nobody's, and the next driver's replaces it
    inline Facts EndOutside(AwayHalf& away, bool left, uint32_t nowMs)
    {
        away.ended = true;
        away.left = left;
        away.endedMs = nowMs;
        return Vanishes(away);
    }

    // The run ends inside while its driver is outside (the party's last wipe). The driver finds its name gone
    template <class Run>
    Facts EndWithoutDriver(Run& run, AwayHalf& away)
    {
        Facts const facts = FactsOf(run);
        run = Run{};
        Vanishes(away);
        return facts;
    }
}

#endif
