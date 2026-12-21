/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCBAGROOMRULES_H
#define _PLAYERBOT_DCBAGROOMRULES_H

#include <cstddef>
#include <cstdint>
#include <vector>

// The game-free rule for a run's grant into full bags (dungeons WE14): a driver step hands the bot an item the
// bots never earned (a key, a quest item it must use); with no free slot the bot makes room as a player would, by
// destroying its cheapest clearly-junk item. Clearly junk: a grey (poor quality) item, else a white weapon or armour
// piece that is not soulbound and has a sell price. Never an equipped item, a quest item, a key, a container or
// quiver, an item in a special bag, a soulbound item that is not grey, anything better than white, or a white that
// is not gear (food, drink, potions, cloth, arrows, a tool, a shirt or tabard). A grey goes before any white; within
// a tier the cheapest stack (sell price times count), then the first in the bags. No such item: nothing is destroyed
// and the grant fails as before (the step's reason `bags_full`). The glue is Util/DcGrantItem.h; pinned by
// tests/dc-bag-room-rules-selftest.cpp.
namespace DcBagRoomRules
{
// The item template's values the rule reads (ItemTemplate.h's numbers).
constexpr uint8_t kQualityPoor = 0;
constexpr uint8_t kQualityCommon = 1;
constexpr uint8_t kClassContainer = 1;
constexpr uint8_t kClassWeapon = 2;
constexpr uint8_t kClassArmor = 4;
constexpr uint8_t kClassQuiver = 11;
constexpr uint8_t kClassQuest = 12;
constexpr uint8_t kClassKey = 13;
constexpr uint8_t kWeaponMisc = 14;  // tools: a mining pick, a smith's hammer
constexpr uint8_t kWeaponFishingPole = 20;
constexpr uint8_t kInvTypeShirt = 4;
constexpr uint8_t kInvTypeTabard = 19;

struct BagItem
{
    uint8_t quality = 0;
    uint8_t itemClass = 0;
    uint8_t subClass = 0;
    uint8_t inventoryType = 0;
    uint32_t sellPrice = 0;  // per unit
    uint32_t count = 1;
    bool soulbound = false;
    bool questItem = false;  // bound to a quest, starts one, or a quest in the bot's log names it
    bool equipped = false;
    bool generalSlot = true;  // in the backpack or a plain bag, a slot the grant can take
};

enum class Tier : uint8_t
{
    Grey,   // taken first
    White,  // a plain white weapon or armour piece
    Keep,   // never destroyed
};

inline Tier TierOf(BagItem const& item)
{
    if (item.equipped || !item.generalSlot || item.questItem)
        return Tier::Keep;
    switch (item.itemClass)
    {
        case kClassContainer:
        case kClassQuiver:
        case kClassQuest:
        case kClassKey:
            return Tier::Keep;
        default:
            break;
    }
    if (item.quality == kQualityPoor)
        return Tier::Grey;
    if (item.quality != kQualityCommon || item.soulbound || item.sellPrice == 0)
        return Tier::Keep;
    if (item.itemClass == kClassWeapon)
        return item.subClass == kWeaponMisc || item.subClass == kWeaponFishingPole ? Tier::Keep : Tier::White;
    if (item.itemClass == kClassArmor)
        return item.inventoryType == kInvTypeShirt || item.inventoryType == kInvTypeTabard ? Tier::Keep : Tier::White;
    return Tier::Keep;
}

// The index of the item to destroy, or -1 when none is clearly junk.
inline int Choose(std::vector<BagItem> const& items)
{
    int best = -1;
    Tier bestTier = Tier::Keep;
    uint64_t bestValue = 0;
    for (std::size_t i = 0; i < items.size(); ++i)
    {
        Tier const tier = TierOf(items[i]);
        if (tier == Tier::Keep)
            continue;
        uint64_t const value = static_cast<uint64_t>(items[i].sellPrice) * items[i].count;
        if (best < 0 || tier < bestTier || (tier == bestTier && value < bestValue))
        {
            best = static_cast<int>(i);
            bestTier = tier;
            bestValue = value;
        }
    }
    return best;
}
}  // namespace DcBagRoomRules

#endif
