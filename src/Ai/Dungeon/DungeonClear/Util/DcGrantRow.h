/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCGRANTROW_H
#define _PLAYERBOT_DCGRANTROW_H

#include "Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h"
#include "EventLog.h"
#include "Player.h"

// The `DungeonRun grant <kind>` row, written on the bot that receives the item, revive or teleport, where it happens.
// value: the item's entry, the yards a teleport moved the bot, 0 for a revive. dungeonMap: 0 takes the bot's map.
inline void RecordGrant(Player* bot, DcRunRowRules::Grant grant, uint32 value = 0, uint32 dungeonMap = 0)
{
    EventLog::DungeonRun(bot, dungeonMap ? dungeonMap : bot->GetMapId(), DcRunRowRules::GrantWord(grant), 0, value);
}

#endif
