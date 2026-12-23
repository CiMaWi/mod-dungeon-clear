/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of what a dungeon route search's answers amount to
// (src/Ai/Dungeon/DungeonClear/Util/DcRouteRules.h, pathing-instances PI5). Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcRouteRules.h"

int main()
{
    using DcRouteRules::Route;
    int passed = 0;
    int failed = 0;
    auto check = [&](DcRouteRules::Search const& search, Route expected, char const* what)
    {
        Route const got = DcRouteRules::Judge(search, 1.5f);
        if (got == expected)
            ++passed;
        else
        {
            ++failed;
            std::cout << "FAIL: " << what << ": " << DcRouteRules::Word(got) << "\n";
        }
    };
    // way, startOffFloor, part, startYd, partEndYd
    check({true, false, false, 0.0f, 0.0f}, Route::Way, "a way");
    check({false, false, false, 0.0f, 0.0f}, Route::None, "no way, the nearest floor not asked yet");
    check({false, true, false, 0.0f, 0.0f}, Route::OffFloor, "a start off the floor is recovery's");
    check({false, true, true, 100.0f, 10.0f}, Route::OffFloor, "a start off the floor takes no part");
    check({false, false, true, 100.0f, 40.0f}, Route::Part, "a part 60 yd nearer");
    check({false, false, true, 40.0f, 38.5f}, Route::Part, "a part nearer by the least");
    check({false, false, true, 40.0f, 39.0f}, Route::None, "a party at the part's end is not sent on it again");
    check({false, false, true, 40.0f, 60.0f}, Route::None, "a part that leads away");
    check({false, false, false, 100.0f, 0.0f}, Route::None, "no part found, whatever its end says");

    // A lane of anchors 10 yd apart: joined at the nearest within 12 yd, else its beginning is searched for.
    struct At
    {
        float x, y, z;
    };
    At const lane[] = {{0.0f, 0.0f, 5.0f}, {10.0f, 0.0f, 5.0f}, {20.0f, 0.0f, 5.0f}};
    auto join = [&](float x, float y, float z, std::size_t expected, char const* what)
    {
        std::size_t const got = DcRouteRules::JoinLane(x, y, z, 3, [&](std::size_t i) { return lane[i]; }, 12.0f, 6.0f);
        if (got == expected)
            ++passed;
        else
        {
            ++failed;
            std::cout << "FAIL: " << what << ": " << got << "\n";
        }
    };
    join(14.0f, 1.0f, 5.0f, 1, "on the lane: the nearest anchor");
    join(20.0f, 11.0f, 7.0f, 2, "beside its end");
    join(-13.0f, 0.0f, 5.0f, 3, "off the lane: the first anchor is searched");
    join(10.0f, 0.0f, 20.0f, 3, "on another level");

    std::cout << "dc-route-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
