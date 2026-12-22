/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the off-floor bound (src/Ai/Dungeon/DungeonClear/Util/DcFloorRules.h, pathing-instances PI2): a
// start further than the core's place bound (7 yd) from its polygon is off the floor. Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <iostream>

#include "Ai/Dungeon/DungeonClear/Util/DcFloorRules.h"

int main()
{
    int passed = 0;
    int failed = 0;
    auto check = [&](float x, float y, float z, bool off, char const* what)
    {
        float const point[] = { x, y, z };
        float const floor[] = { 0.0f, 0.0f, 0.0f };
        if (DcFloorRules::OffFloor(point, floor, 7.0f) == off)
            ++passed;
        else
        {
            ++failed;
            std::cout << "FAIL: " << what << "\n";
        }
    };
    check(0.0f, 9.6f, 0.0f, true, "9.6 yd over the floor is off it");
    check(0.0f, -9.6f, 0.0f, true, "9.6 yd under the floor is off it");
    check(0.0f, 7.0f, 0.0f, false, "7 yd is the bound: still on it");
    check(0.0f, 0.5f, 0.0f, false, "standing");
    check(5.0f, 5.0f, 2.0f, true, "the distance is three-dimensional");
    check(3.0f, 5.0f, 3.0f, false, "a corner of the low box stays on it");

    std::cout << "dc-floor-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
