/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCFACTIONOBJECTIVEREGISTRY_H
#define _PLAYERBOT_DCFACTIONOBJECTIVEREGISTRY_H

#include "Common.h"
#include "SharedDefines.h"

// Bosses one team can never fight. Some encounters are friendly to one team and hostile to the other: for the
// friendly team DungeonBossesValue reclassifies the entry from a kill boss to a travel objective (the party clears
// its way to the spot and moves on); the hostile team keeps the boss.
//
// The reclassification is a choice of the run, not a change of the dungeon: the section kernel (DcSectionPoints)
// still cuts a section at such a boss, so both teams number a dungeon's sections alike (dungeons WD30). For the
// friendly team that section's boss never dies, so its run writes no `boss` row and no `section` row for it; the
// next credit writes its own section's number.
//
// This table is data only (no Player, no Map).
namespace DcFactionObjective
{
    struct Rule
    {
        uint32 mapId;
        uint32 entry;
        TeamId friendlyTeam;  // the team that treats the boss as a flyby objective
    };

    // Uldaman (70): The Lost Dwarves (credit Baelog 6906, faction 122): friendly to Alliance, hostile to Horde
    // (faction 122: ourMask/friendMask Alliance, enemyMask Horde, verified in factiontemplate_dbc).
    inline constexpr Rule kRules[] =
    {
        { 70, 6906, TEAM_ALLIANCE },
    };

    // True when `team` passes `entry` on `mapId` as an objective.
    inline constexpr bool FriendlyTo(uint32 mapId, uint32 entry, TeamId team)
    {
        for (Rule const& rule : kRules)
            if (rule.mapId == mapId && rule.entry == entry && rule.friendlyTeam == team)
                return true;
        return false;
    }

    // True when some team passes `entry` on `mapId` as an objective.
    inline constexpr bool Any(uint32 mapId, uint32 entry)
    {
        for (Rule const& rule : kRules)
            if (rule.mapId == mapId && rule.entry == entry)
                return true;
        return false;
    }
}

#endif
