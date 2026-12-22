/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCGRANTITEM_H
#define _PLAYERBOT_DCGRANTITEM_H

#include "Ai/Dungeon/DungeonClear/Util/DcGrantRow.h"
#include "Item.h"
#include "Log.h"
#include "LootAction.h"
#include "Player.h"
#include "Playerbots.h"

// A run's item grant (dungeons WE14): a driver step hands the bot one item the bots never earned (a key, a quest
// item it must use), written as `grant item <entry>`. Full bags: the bot first makes room by the one rule for every
// item given up for room (LootRoom::MakeRoomFor, dungeons WF12b), written as `grant room <that item's entry>`; when
// nothing may go, the grant fails, the step's reason `bags_full`. Map thread; called only when the bot lacks the item,
// so the scan of the bags (on a full bag only) runs once per grant attempt.
namespace DcGrantItem
{
// Puts one `entry` into the bags, making room when they are full, and writes the grant row; false when the
// bags could not take it.
inline bool Grant(Player* bot, uint32 entry)
{
    ItemPosCountVec dest;
    InventoryResult const fit = bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, entry, 1);
    PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
    if (botAI && (fit == EQUIP_ERR_INVENTORY_FULL || fit == EQUIP_ERR_BAG_FULL))
    {
        uint32 destroyed = 0;
        bool const room = LootRoom::MakeRoomFor(botAI, entry, 1, &destroyed);
        if (destroyed)
            RecordGrant(bot, DcRunRowRules::Grant::Room, destroyed);
        if (!room)
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] bags full for item {}: nothing to give up for it",
                     bot->GetName(), entry);
    }
    if (!bot->AddItem(entry, 1))
        return false;
    RecordGrant(bot, DcRunRowRules::Grant::Item, entry);
    return true;
}
}  // namespace DcGrantItem

#endif
