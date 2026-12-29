/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSTOPRULES_H
#define _PLAYERBOT_DCSTOPRULES_H

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"

// The game-free half of a run across a server stop (dungeons WD9d, plan section 3.8.3): the progress the driver hands
// mod-playerbots' DungeonRunMgr at the save (its `exportProgress` hook, stored unread in the run's row) and reads back
// at the resume, its format version, and the passed marks a resume drops for steps flagged to redo after a reload
// (DungeonEvent::redoAfterReload). The glue (Util/DcRunStop.cpp) only gathers and applies the values; the text is
// decided here, pinned by tests/dc-stop-rules-selftest.cpp.
namespace DcStopRules
{
    // The progress format the export writes and the resume reads (DriverHooks.version, never 0). A row of another
    // version is refused, and the coordinator ends that run `version`.
    constexpr uint8_t VERSION = 2;  // 2: a raid's tries (PvE development WPE43)

    // What a run carries across the stop: the four sets `dc on` clears, the sticky boss, the wipe count and its place,
    // a raid's tries per boss, the run's elapsed seconds. Everything else is rebuilt at the resume.
    struct Progress
    {
        std::vector<uint32_t> passed;         // "dungeon clear cleared anchors": passed points and latched events
        std::vector<uint32_t> skipped;        // "dungeon clear skipped"
        std::vector<uint32_t> seenBosses;     // "dungeon clear seen bosses"
        std::vector<uint32_t> seenDueEvents;  // "dungeon clear seen due events"
        uint32_t stickyBoss = 0;              // "dungeon clear sticky boss"
        uint32_t wipePoint = 0;               // DcWipeRules::Count
        uint32_t wipes = 0;
        std::vector<DcWipeRules::BossTries> raidTries;  // DcRunState::raidTries
        uint32_t elapsedSeconds = 0;  // since the run's start: the end row's minutes go on counting
    };

    namespace Detail
    {
        inline void PutSet(std::string& out, char key, std::vector<uint32_t> values)
        {
            std::sort(values.begin(), values.end());
            values.erase(std::unique(values.begin(), values.end()), values.end());
            out += key;
            out += ':';
            for (size_t i = 0; i < values.size(); ++i)
            {
                if (i)
                    out += ',';
                out += std::to_string(values[i]);
            }
        }

        inline void PutNumbers(std::string& out, char key, std::vector<uint32_t> const& values)
        {
            out += key;
            out += ':';
            for (size_t i = 0; i < values.size(); ++i)
            {
                if (i)
                    out += ',';
                out += std::to_string(values[i]);
            }
        }

        // One decimal uint32 with no sign, no blanks, no leading junk; false on anything else or an overflow.
        inline bool ParseNumber(std::string const& text, uint32_t& out)
        {
            if (text.empty() || text.size() > 10)
                return false;
            uint64_t value = 0;
            for (char const c : text)
            {
                if (c < '0' || c > '9')
                    return false;
                value = value * 10 + static_cast<uint64_t>(c - '0');
            }
            if (value > UINT32_MAX)
                return false;
            out = static_cast<uint32_t>(value);
            return true;
        }

        // "<key>:<n>,<n>,..." (an empty list is "<key>:"); false when the key differs or a number is malformed.
        inline bool ParseField(std::string const& field, char key, std::vector<uint32_t>& out)
        {
            out.clear();
            if (field.size() < 2 || field[0] != key || field[1] != ':')
                return false;
            std::string const body = field.substr(2);
            if (body.empty())
                return true;
            size_t start = 0;
            while (true)
            {
                size_t const comma = body.find(',', start);
                uint32_t value = 0;
                if (!ParseNumber(body.substr(start, comma == std::string::npos ? std::string::npos : comma - start),
                                 value))
                    return false;
                out.push_back(value);
                if (comma == std::string::npos)
                    return true;
                start = comma + 1;
            }
        }

        inline bool ParseScalar(std::string const& field, char key, uint32_t& out)
        {
            std::vector<uint32_t> values;
            if (!ParseField(field, key, values) || values.size() != 1)
                return false;
            out = values[0];
            return true;
        }
    }  // namespace Detail

    // The progress as its row's text: "p:<passed>|s:<skipped>|b:<seen bosses>|e:<seen due events>|k:<sticky boss>|
    // w:<wipe place>,<wipes>|t:<elapsed seconds>|r:<boss>,<tries>,<flat>,<best left pct>,<given up 0|1>,...", each set
    // sorted and without repeats, the tries in their order. Never empty.
    inline std::string Export(Progress const& progress)
    {
        std::string out;
        Detail::PutSet(out, 'p', progress.passed);
        out += '|';
        Detail::PutSet(out, 's', progress.skipped);
        out += '|';
        Detail::PutSet(out, 'b', progress.seenBosses);
        out += '|';
        Detail::PutSet(out, 'e', progress.seenDueEvents);
        out += '|';
        Detail::PutNumbers(out, 'k', {progress.stickyBoss});
        out += '|';
        Detail::PutNumbers(out, 'w', {progress.wipePoint, progress.wipes});
        out += '|';
        Detail::PutNumbers(out, 't', {progress.elapsedSeconds});
        std::vector<uint32_t> tries;
        for (DcWipeRules::BossTries const& t : progress.raidTries)
            tries.insert(tries.end(), {t.boss, t.tries, t.flat, t.bestLeftPct, t.givenUp ? 1u : 0u});
        out += '|';
        Detail::PutNumbers(out, 'r', tries);
        return out;
    }

    // The row's text back into a progress. False (and `out` unspecified): another version, an empty text, or any
    // field missing, out of order or malformed; a run whose progress cannot be read does not go on.
    inline bool Parse(std::string const& text, uint8_t version, Progress& out)
    {
        if (version != VERSION || text.empty())
            return false;

        std::vector<std::string> fields;
        size_t start = 0;
        while (true)
        {
            size_t const bar = text.find('|', start);
            fields.push_back(text.substr(start, bar == std::string::npos ? std::string::npos : bar - start));
            if (bar == std::string::npos)
                break;
            start = bar + 1;
        }
        if (fields.size() != 8)
            return false;

        Progress read;
        std::vector<uint32_t> wipe;
        std::vector<uint32_t> tries;
        if (!Detail::ParseField(fields[0], 'p', read.passed) || !Detail::ParseField(fields[1], 's', read.skipped) ||
            !Detail::ParseField(fields[2], 'b', read.seenBosses) ||
            !Detail::ParseField(fields[3], 'e', read.seenDueEvents) ||
            !Detail::ParseScalar(fields[4], 'k', read.stickyBoss) || !Detail::ParseField(fields[5], 'w', wipe) ||
            wipe.size() != 2 || !Detail::ParseScalar(fields[6], 't', read.elapsedSeconds) ||
            !Detail::ParseField(fields[7], 'r', tries) || tries.size() % 5 != 0)
            return false;
        for (size_t i = 0; i < tries.size(); i += 5)
        {
            if (tries[i + 4] > 1)
                return false;
            read.raidTries.push_back({tries[i], tries[i + 1], tries[i + 2], tries[i + 3], tries[i + 4] == 1});
        }
        read.wipePoint = wipe[0];
        read.wipes = wipe[1];
        out = std::move(read);
        return true;
    }

    // After a reload, the steps flagged to redo run again: their passed marks (and a skip of them) go, every other
    // mark stays. `redoKeys`: the latch keys of the map's redo steps (an anchored event's objective entry, a
    // conditional event's synthetic key).
    inline void DropRedo(Progress& progress, std::vector<uint32_t> const& redoKeys)
    {
        auto const drop = [&redoKeys](std::vector<uint32_t>& set)
        {
            set.erase(std::remove_if(set.begin(), set.end(), [&redoKeys](uint32_t key)
                                     { return std::find(redoKeys.begin(), redoKeys.end(), key) != redoKeys.end(); }),
                      set.end());
        };
        drop(progress.passed);
        drop(progress.skipped);
    }

    // The resumed run's start stamp: `elapsedSeconds` before `nowMs`, so the end row's minutes go on counting
    // (DcRunRowRules::Minutes). The difference wraps like getMSTimeDiff (a restarted server's clock is small); never
    // 0, which reads as an unknown start.
    inline uint32_t StartStamp(uint32_t nowMs, uint32_t elapsedSeconds)
    {
        uint32_t const elapsedMs =
            elapsedSeconds > UINT32_MAX / 1000u ? UINT32_MAX : static_cast<uint32_t>(elapsedSeconds * 1000u);
        uint32_t const start = nowMs - elapsedMs;
        return start ? start : 1u;
    }
}  // namespace DcStopRules

#endif  // _PLAYERBOT_DCSTOPRULES_H
