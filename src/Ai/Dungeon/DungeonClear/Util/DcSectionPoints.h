/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSECTIONPOINTS_H
#define _PLAYERBOT_DCSECTIONPOINTS_H

#include <unordered_set>
#include <vector>

#include "ObjectMgr.h"
#include "Ai/Dungeon/DungeonClear/Data/DcFactionObjectiveRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonClearRouteRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSectionRules.h"

// The section kernel's input from the game (dungeons WD29): a driver roster as DcSectionRules points and hints. One
// conversion for both readers, so they cut the same sections: the console listing `dc sections` (the bot-less roster,
// normal difficulty) and the run's `section` row (the run owner's own roster, wing filtered, at a boss credit on the
// map's thread). Reads only the roster and the server's read-only encounter and route tables.
namespace DcSectionPoints
{
    // The roster's points on `mapId`. `encounters` is the map's encounter list a credit reads; a boss is `credited`
    // when its kill sets one of its kill bits and nothing else (no script boss state or instance data) completes it.
    // nullptr: no boss is credited. A boss one team passes as an objective (DcFactionObjectiveRegistry.h) stays a
    // boss here, so a run's roster cuts the dungeon's sections whatever its team (dungeons WD30).
    inline std::vector<DcSectionRules::Point> Points(uint32 mapId, std::vector<DungeonBossInfo> const& roster,
                                                     DungeonEncounterList const* encounters)
    {
        std::unordered_set<uint32> bits;
        if (encounters)
            for (DungeonEncounter const* encounter : *encounters)
                if (encounter && encounter->dbcEntry)
                    bits.insert(encounter->dbcEntry->encounterIndex);

        std::vector<DcSectionRules::Point> points;
        points.reserve(roster.size());
        for (DungeonBossInfo const& info : roster)
        {
            DcSectionRules::Point point;
            point.entry = info.entry;
            point.encounterIndex = info.encounterIndex;
            point.orderKey = BossOrderKey(info);
            point.boss = info.kind == DungeonAnchorKind::Boss ||
                         (info.kind == DungeonAnchorKind::Objective && DcFactionObjective::Any(mapId, info.entry));
            point.credited = point.boss && info.doneBossStateIndex < 0 && info.doneInstanceDataId < 0 &&
                             bits.count(info.encounterIndex);
            point.skip = info.skipByDesign;
            point.eventId = info.eventId;
            point.x = info.x;
            point.y = info.y;
            point.z = info.z;
            points.push_back(point);
        }
        return points;
    }

    // The authored waypoint hints of the roster's entries on `difficulty`.
    inline std::vector<DcSectionRules::Hint> Hints(uint32 mapId, Difficulty difficulty,
                                                   std::vector<DungeonBossInfo> const& roster)
    {
        std::vector<DcSectionRules::Hint> hints;
        for (DungeonBossInfo const& info : roster)
            if (std::vector<WaypointHint> const* const route =
                    DungeonClearRouteRegistry::Get(mapId, difficulty, info.entry))
                for (WaypointHint const& hint : *route)
                    hints.push_back({info.entry, hint.x, hint.y, hint.z});
        return hints;
    }

    // Authored section starts (DcSectionRules::Build's `starts`), by the boss the section follows. Dire Maul east
    // (dungeons WD23-iii): Hydrospawn (13280) stands on a pool floor the party's floor does not join; the next
    // section starts on the floor beside it, where a party that had killed him got a complete route onward.
    inline std::vector<DcSectionRules::Hint> Starts(uint32 mapId)
    {
        std::vector<DcSectionRules::Hint> starts;
        if (mapId == 429)
            starts.push_back({13280, 11.9f, -444.4f, -58.6f});
        // Blackfathom Deeps: Old Serra'kis swims at a pool's floor. The next section starts at the pool's ramp
        if (mapId == 48)
            starts.push_back({4830, -740.39f, -2.38f, -31.28f});
        return starts;
    }
}

#endif  // _PLAYERBOT_DCSECTIONPOINTS_H
