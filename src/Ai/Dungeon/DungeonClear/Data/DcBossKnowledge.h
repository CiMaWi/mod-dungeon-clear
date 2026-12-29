/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCBOSSKNOWLEDGE_H
#define _PLAYERBOT_DCBOSSKNOWLEDGE_H

#include <cstdint>

#include "EncounterBookRules.h"

// Which of the driver's own boss rules are knowledge of a fight (living-world pve-development WPE22b): the rows of
// the registries listed here apply only to a bot whose copy of the encounter book knows the DungeonEncounter. Every
// other row is the way through an instance (route, doors, events, trash pulls, ground danger, combat bugs) and is
// never held back. Game-free, so an offline selftest can feed it.
namespace DcBossKnowledge
{
    constexpr uint32_t WAY_THROUGH = 0;

    enum class Registry : uint8_t
    {
        TargetExclusion,  // whom not to hit
        RoomAggro,        // clear the room before the pull
        BossPullback      // where the boss has to be fought
    };

    struct Row
    {
        Registry registry;
        uint32_t mapId;
        uint32_t entry;      // the registry row's creature
        uint32_t encounter;  // a DungeonEncounter id
    };

    inline constexpr Row kFights[] = {
        { Registry::TargetExclusion, 469, 12435, 610 },
        { Registry::TargetExclusion, 650, 34928, 338 },

        { Registry::RoomAggro, 36, 1763, 163 },
        { Registry::RoomAggro, 109, 5710, 488 },
        // one encounter, two flagged creatures
        { Registry::RoomAggro, 189, 3976, 450 },
        { Registry::RoomAggro, 189, 3977, 450 },
        { Registry::RoomAggro, 229, 10363, 280 },
        { Registry::RoomAggro, 230, 9019, 245 },
        { Registry::RoomAggro, 289, 10432, 455 },
        { Registry::RoomAggro, 289, 10433, 454 },
        { Registry::RoomAggro, 532, 15687, 653 },
        { Registry::RoomAggro, 554, 19221, 515 },
        { Registry::RoomAggro, 555, 18667, 209 },
        { Registry::RoomAggro, 557, 18341, 203 },
        { Registry::RoomAggro, 601, 28684, 216 },
        { Registry::RoomAggro, 604, 29304, 383 },
        { Registry::RoomAggro, 650, 34701, 334 },
        { Registry::RoomAggro, 650, 34702, 334 },
        { Registry::RoomAggro, 650, 34703, 334 },
        { Registry::RoomAggro, 650, 34705, 334 },
        { Registry::RoomAggro, 650, 35569, 334 },
        { Registry::RoomAggro, 650, 35570, 334 },
        { Registry::RoomAggro, 650, 35571, 334 },
        { Registry::RoomAggro, 650, 35572, 334 },
        { Registry::RoomAggro, 650, 35617, 334 },

        { Registry::BossPullback, 229, 10430, 279 },
    };

    // The encounter a registry row is knowledge of; WAY_THROUGH for a row that is not listed.
    constexpr uint32_t EncounterFor(Registry registry, uint32_t mapId, uint32_t entry)
    {
        for (Row const& row : kFights)
            if (row.registry == registry && row.mapId == mapId && row.entry == entry)
                return row.encounter;
        return WAY_THROUGH;
    }

    inline bool Applies(uint32_t encounter, EncounterBookRules::View const& knowledge)
    {
        return encounter == WAY_THROUGH || knowledge.Knows(encounter);
    }
}

#endif  // _PLAYERBOT_DCBOSSKNOWLEDGE_H
