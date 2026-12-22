/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCGRANTITEM_H
#define _PLAYERBOT_DCGRANTITEM_H

#include <algorithm>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcBagRoomRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcGrantRow.h"
#include "Bag.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"

// A run's item grant (dungeons WE14): a driver step hands the bot one item the bots never earned (a key, a quest
// item it must use), written as `grant item <entry>`. Full bags: the bot first makes room as a player would, by
// destroying its cheapest clearly-junk item (Util/DcBagRoomRules.h), written as `grant room <that item's entry>`; with
// no such item nothing is destroyed and the grant fails, the step's reason `bags_full`. Map thread; called only when
// the bot lacks the item, so the scan of the bags (on a full bag only) runs once per grant attempt.
namespace DcGrantItem
{
// The items a quest in the bot's log names (to collect, its source items, the item it started with): a quest item to
// the bot whatever its template says (a grey or white drop a quest asks for; WE12-14 review). At most 25 quests.
inline std::vector<uint32> QuestLogItems(Player* bot)
{
    std::vector<uint32> needed;
    for (uint16 i = 0; i < bot->GetQuestLogSize(); ++i)
    {
        uint32 const questId = bot->GetQuestSlotQuestId(i);
        Quest const* quest = questId ? sObjectMgr->GetQuestTemplate(questId) : nullptr;
        if (!quest)
            continue;
        for (uint32 entry : quest->RequiredItemId)
            if (entry)
                needed.push_back(entry);
        for (uint32 entry : quest->ItemDrop)
            if (entry)
                needed.push_back(entry);
        if (quest->GetSrcItemId())
            needed.push_back(quest->GetSrcItemId());
    }
    return needed;
}

// Destroys the bot's cheapest clearly-junk bag item; false when none qualifies.
inline bool MakeRoom(Player* bot, uint32 forEntry)
{
    std::vector<uint32> const questItems = QuestLogItems(bot);
    struct Where
    {
        uint8 bag;
        uint8 slot;
        Item* item;
    };
    std::vector<DcBagRoomRules::BagItem> items;
    std::vector<Where> where;
    auto add = [&](Item* item, uint8 bag, uint8 slot, bool generalSlot)
    {
        ItemTemplate const* proto = item->GetTemplate();
        if (!proto)
            return;
        DcBagRoomRules::BagItem b;
        b.quality = static_cast<uint8_t>(proto->Quality);
        b.itemClass = static_cast<uint8_t>(proto->Class);
        b.subClass = static_cast<uint8_t>(proto->SubClass);
        b.inventoryType = static_cast<uint8_t>(proto->InventoryType);
        b.sellPrice = proto->SellPrice;
        b.count = item->GetCount();
        b.soulbound = item->IsSoulBound();
        b.questItem = proto->Bonding == BIND_QUEST_ITEM || proto->StartQuest != 0 ||
                      std::find(questItems.begin(), questItems.end(), item->GetEntry()) != questItems.end();
        b.equipped = item->IsEquipped();
        b.generalSlot = generalSlot;
        items.push_back(b);
        where.push_back({bag, slot, item});
    };
    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        if (Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            add(item, INVENTORY_SLOT_BAG_0, slot, true);
    for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
    {
        Bag* bag = bot->GetBagByPos(bagSlot);
        if (!bag)
            continue;
        ItemTemplate const* bagProto = bag->GetTemplate();
        bool const general = bagProto && bagProto->SubClass == ITEM_SUBCLASS_CONTAINER;
        for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
            if (Item* item = bag->GetItemByPos(static_cast<uint8>(slot)))
                add(item, bagSlot, static_cast<uint8>(slot), general);
    }

    int const pick = DcBagRoomRules::Choose(items);
    if (pick < 0)
    {
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] bags full for item {}: no clearly junk item to make room",
                 bot->GetName(), forEntry);
        return false;
    }
    Where const& w = where[pick];
    DcBagRoomRules::BagItem const& b = items[pick];
    uint32 const entry = w.item->GetEntry();
    LOG_INFO("playerbots.dungeonclear",
             "[DC:{}] bags full for item {}: destroyed item {} x{} (quality {}, class {}, sell {}) to make room",
             bot->GetName(), forEntry, entry, b.count, b.quality, b.itemClass, b.sellPrice);
    RecordGrant(bot, DcRunRowRules::Grant::Room, entry);
    bot->DestroyItem(w.bag, w.slot, true);
    return true;
}

// Puts one `entry` into the bags, making room when they are full, and writes the grant row; false when the
// bags could not take it.
inline bool Grant(Player* bot, uint32 entry)
{
    ItemPosCountVec dest;
    InventoryResult const fit = bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, entry, 1);
    if (fit == EQUIP_ERR_INVENTORY_FULL || fit == EQUIP_ERR_BAG_FULL)
        MakeRoom(bot, entry);
    if (!bot->AddItem(entry, 1))
        return false;
    RecordGrant(bot, DcRunRowRules::Grant::Item, entry);
    return true;
}
}  // namespace DcGrantItem

#endif
