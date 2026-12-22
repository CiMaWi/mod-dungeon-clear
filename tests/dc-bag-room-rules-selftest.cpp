/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of which bag item a bot destroys to make room for a run's grant
// (src/Ai/Dungeon/DungeonClear/Util/DcBagRoomRules.h, dungeons WE14): a grey first, else a plain white weapon or armour
// piece, the cheapest stack of its tier; never an equipped item, a quest item, a key, a container, an item in a
// special bag, a soulbound item that is not grey, anything better than white, or a white that is not gear (food,
// drink, cloth, arrows, tools). Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>`
// (tests/selftests.json).
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcBagRoomRules.h"

namespace
{
int passed = 0;
int failed = 0;

void Check(bool ok, std::string const& what)
{
    if (ok)
        ++passed;
    else
    {
        ++failed;
        std::cout << "FAIL: " << what << "\n";
    }
}

using DcBagRoomRules::BagItem;
using DcBagRoomRules::Choose;

// quality, class, subclass, inventory type, sell price per unit, count, soulbound
BagItem Make(uint8_t quality, uint8_t itemClass, uint8_t subClass, uint8_t inventoryType, uint32_t sellPrice,
             uint32_t count = 1, bool soulbound = false)
{
    BagItem i;
    i.quality = quality;
    i.itemClass = itemClass;
    i.subClass = subClass;
    i.inventoryType = inventoryType;
    i.sellPrice = sellPrice;
    i.count = count;
    i.soulbound = soulbound;
    return i;
}

BagItem Grey(uint32_t sellPrice, uint32_t count = 1) { return Make(0, 15, 0, 0, sellPrice, count); }
BagItem WhiteSword(uint32_t sellPrice) { return Make(1, 2, 8, 17, sellPrice); }
BagItem WhiteMantle(uint32_t sellPrice) { return Make(1, 4, 1, 3, sellPrice); }

bool Alone(BagItem const& item) { return Choose({item}) == 0; }
}  // namespace

int main()
{
    // The order: a grey before any white, then the cheapest stack of the tier, then the first in the bags.
    Check(Choose({WhiteSword(9), Grey(50)}) == 1, "a grey is taken before a cheaper white");
    Check(Choose({Grey(40), Grey(12, 2), Grey(30)}) == 1, "the cheapest grey stack (12 x 2 = 24 below 30 and 40)");
    Check(Choose({WhiteMantle(301), WhiteSword(9), WhiteMantle(366)}) == 1, "the cheapest white piece");
    Check(Choose({Grey(10), Grey(10)}) == 0, "a tie takes the first");
    Check(Choose({}) == -1, "empty bags: nothing to destroy");

    // The kinds of clearly junk.
    Check(Alone(Grey(0)), "a grey with no sell price is still junk");
    {
        BagItem g = Grey(5);
        g.soulbound = true;
        Check(Alone(g), "a soulbound grey is junk");
    }
    Check(Alone(WhiteSword(9)), "a plain white weapon is junk");
    Check(Alone(WhiteMantle(301)), "a plain white armour piece is junk");

    // The never-list.
    {
        BagItem g = Grey(5);
        g.equipped = true;
        Check(!Alone(g), "never an equipped item");
    }
    {
        BagItem g = Grey(5);
        g.questItem = true;
        Check(!Alone(g), "never a quest item");
    }
    {
        BagItem g = Grey(5);
        g.generalSlot = false;
        Check(!Alone(g), "never an item in a special bag (its slot does not take the grant)");
    }
    Check(!Alone(Make(0, 12, 0, 0, 0)), "never a quest-class item");
    Check(!Alone(Make(1, 13, 0, 0, 0)), "never a key");
    Check(!Alone(Make(0, 1, 0, 18, 5)), "never a container");
    Check(!Alone(Make(1, 11, 2, 18, 5)), "never a quiver");
    Check(!Alone(Make(1, 4, 3, 3, 432, 1, true)), "never a soulbound white");
    Check(!Alone(Make(2, 4, 2, 7, 611)), "never a green");
    Check(!Alone(Make(3, 2, 4, 21, 3134, 1, true)), "never a blue");
    Check(!Alone(Make(1, 0, 5, 0, 25, 20)), "never food or drink");
    Check(!Alone(Make(1, 0, 1, 0, 75, 19)), "never a potion");
    Check(!Alone(Make(1, 7, 5, 0, 33, 5)), "never cloth or other trade goods");
    Check(!Alone(Make(1, 6, 2, 24, 0, 994)), "never ammunition");
    Check(!Alone(Make(1, 2, 14, 13, 16)), "never a tool (a mining pick, a smith's hammer)");
    Check(!Alone(Make(1, 2, 20, 17, 5)), "never a fishing pole");
    Check(!Alone(Make(1, 4, 0, 4, 1)), "never a shirt");
    Check(!Alone(Make(1, 4, 0, 19, 1)), "never a tabard");
    Check(!Alone(Make(1, 4, 1, 3, 0)), "never a white piece with no sell price");
    Check(!Alone(Make(1, 15, 0, 0, 1, 1, true)), "never a soulbound white miscellaneous item (a hearthstone)");

    // A failing owner's bags in WE14's run 2 (no grey; whites, greens and blues): the cheapest white weapon.
    std::vector<BagItem> const owner{
        Make(1, 15, 0, 0, 0, 1, true),     // hearthstone
        Make(1, 6, 2, 24, 0, 994),         // arrows
        Make(1, 0, 5, 0, 0, 20),           // conjured water
        Make(1, 7, 7, 0, 2, 3),            // stone
        Make(1, 2, 14, 13, 3),             // smith's hammer
        Make(1, 0, 5, 0, 6),               // meat
        Make(1, 2, 8, 17, 9),              // a worn two-handed sword
        Make(1, 2, 14, 13, 16),            // mining pick
        Make(1, 0, 5, 0, 25, 20),          // drink
        Make(1, 7, 5, 0, 33, 5),           // cloth
        Make(1, 0, 8, 0, 40, 20),          // sharpening stones
        Make(1, 0, 1, 0, 75, 19),          // potions
        Make(1, 4, 1, 3, 301),             // a cloth mantle
        Make(1, 4, 2, 3, 366),             // a leather mantle
        Make(2, 4, 2, 7, 611),             // green leggings
        Make(3, 2, 4, 21, 3134, 1, true),  // a blue mace
    };
    Check(Choose(owner) == 6, "a failing owner's bags: the worn sword (white weapon, 9 copper)");
    std::vector<BagItem> nothing(owner.begin(), owner.begin() + 6);
    nothing.push_back(owner[7]);
    nothing.push_back(owner[14]);
    Check(Choose(nothing) == -1, "no clearly junk item in the bags: nothing is destroyed");

    std::cout << "dc-bag-room-rules: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
