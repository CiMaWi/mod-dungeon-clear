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

    // A door at the origin facing +x: 0.9 yd thick along x, 8 yd wide. Pad 2 yd.
    DcRouteRules::DoorPanel const panel{-0.7f, 0.3f, -4.0f, 4.0f};
    // Whether a route through these world points leads through a door at (doorX, doorY), walker first.
    auto through = [&](float doorX, float doorY, float orientation, std::vector<DcRouteRules::DoorPoint> points)
    {
        for (DcRouteRules::DoorPoint& point : points)
            point = DcRouteRules::ToDoorLocal(doorX, doorY, orientation, point.x, point.y);
        DcRouteRules::DoorPoint const walker = points.front();
        points.erase(points.begin());
        return DcRouteRules::LastPastDoor(panel, walker, points, 2.0f);
    };
    auto door = [&](bool ok, char const* what)
    {
        if (ok)
            ++passed;
        else
        {
            ++failed;
            std::cout << "FAIL: " << what << "\n";
        }
    };
    door(through(0, 0, 0, {{-20, 0}, {-5, 0}, {20, 0}}) == 1, "through from one side");
    door(through(0, 0, 0, {{20, 0}, {5, 0}, {-20, 0}}) == 1, "through from the other side");
    door(through(0, 0, 0, {{-10, -6}, {10, 6}}) == 0, "through at a slant");
    door(through(0, 0, 0, {{-20, 0}, {-5, 0}}) == -1, "a route that ends before the door");
    door(through(0, 0, 0, {{-20, 0}, {2.0f, 0}}) == -1, "a route that ends within the pad");
    door(through(0, 0, 0, {{-20, 10}, {-1, 10}}) == -1, "a route that ends beside it");
    door(through(0, 0, 0, {{-20, 0}, {-3, 0}, {-3, 30}}) == -1, "a route that turns away in front of it");
    door(through(0, 0, 0, {{-20, 0}, {40, 0}, {120, 0}}) == 1, "a point past the look-ahead counts");
    // Two doors in one route, the second behind the route's end.
    door(through(0, 0, 0, {{-10, 0}, {10, 0}, {15, 0}}) == 1, "the first of two doors");
    door(through(18, 0, 0, {{-10, 0}, {10, 0}, {15, 0}}) == -1, "the second of two doors, behind the goal");
    // The night's numbers (dungeons-4 Facts 5): the door behind the boss, the boss 2.6 yd in front of it, the
    // parties where they stood. A frame that mirrors the door's puts the boss inside its footprint.
    float const nightX = -118.11f;
    float const nightY = 2161.86f;
    float const facing = 2.76635f;
    DcRouteRules::DoorPoint const boss{-120.7f, 2162.0f};
    for (DcRouteRules::DoorPoint const party : {DcRouteRules::DoorPoint{-145.6f, 2167.9f},
             DcRouteRules::DoorPoint{-145.5f, 2176.2f}, DcRouteRules::DoorPoint{-147.3f, 2168.4f},
             DcRouteRules::DoorPoint{-139.4f, 2165.7f}})
        door(through(nightX, nightY, facing, {party, boss}) == -1, "the night's door behind the boss");
    DcRouteRules::DoorPoint const local = DcRouteRules::ToDoorLocal(nightX, nightY, facing, boss.x, boss.y);
    door(local.x > 2.3f && std::fabs(local.y) < 1.5f, "the boss stands in front of the panel, not in its plane");
    door(through(nightX, nightY, facing, {{-145.6f, 2167.9f}, boss, {-108.0f, 2157.8f}}) == 1,
         "a route that goes on through that door");

    // A walker in the doorway of a shut door (dungeons-5 DN3): where the route leaves it, for the ray to ask.
    auto out = [&](DcRouteRules::DoorPoint walker, std::vector<DcRouteRules::DoorPoint> const& points)
    { return DcRouteRules::OutOfDoorway(panel, walker, points, 2.0f); };
    door(out({-0.5f, -0.9f}, {{-1, -2}, {-3, -4}, {-7, -9}}) == 1, "in the doorway, half a yard past its middle");
    door(out({0.2f, 0}, {{1, 0}, {5, 0}}) == 1, "in the doorway, the route back the way it came");
    door(out({-0.5f, 0}, {{-1, 0}, {1, 0}}) == -1, "in the doorway, the route ends there");
    door(out({-3.5f, 0}, {{-5, 0}, {-9, 0}}) == -1, "in front of the door");
    door(out({-0.5f, 7}, {{-5, 7}}) == -1, "in the door's plane, but beside it");

    std::cout << "dc-route-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
