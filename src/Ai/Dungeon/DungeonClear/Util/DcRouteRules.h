/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCROUTERULES_H
#define _PLAYERBOT_DCROUTERULES_H

#include <cmath>
#include <cstddef>
#include <vector>

// What a dungeon route search's answers amount to (pathing-instances PI5), and whether a route goes through a door
// (dungeons WJ22). Pure: no game state.
namespace DcRouteRules
{
struct DoorPoint
{
    float x = 0.0f;
    float y = 0.0f;
};

// A door's panel seen from above, in the door's own frame, scaled. The thinner side is the way through.
struct DoorPanel
{
    float minX = 0.0f;
    float maxX = 0.0f;
    float minY = 0.0f;
    float maxY = 0.0f;
};

// A world point in the frame of a door at (doorX, doorY) facing `orientation`: the model's rotation undone.
inline DoorPoint ToDoorLocal(float doorX, float doorY, float orientation, float x, float y)
{
    float const s = std::sin(orientation);
    float const c = std::cos(orientation);
    float const dx = x - doorX;
    float const dy = y - doorY;
    return {dx * c + dy * s, dy * c - dx * s};
}

// The index of the last route point beyond the door: on the other side of the panel from the walker, farther from its
// middle than half its thickness plus `pad`. -1: the route does not go through; its goal is on the walker's side.
// Door-local points; a leg that ends at or before this index leads through.
inline int LastPastDoor(DoorPanel const& panel, DoorPoint walker, std::vector<DoorPoint> const& route, float pad)
{
    bool const thinX = panel.maxX - panel.minX <= panel.maxY - panel.minY;
    float const lo = thinX ? panel.minX : panel.minY;
    float const hi = thinX ? panel.maxX : panel.maxY;
    float const middle = (lo + hi) * 0.5f;
    float const reach = (hi - lo) * 0.5f + pad;
    float const side = (thinX ? walker.x : walker.y) < middle ? 1.0f : -1.0f;  // the sign of the other side
    for (std::size_t i = route.size(); i > 0; --i)
        if (((thinX ? route[i - 1].x : route[i - 1].y) - middle) * side > reach)
            return static_cast<int>(i - 1);
    return -1;
}

// The index of the first route point out of the doorway, for a walker who stands in it: within half the panel's
// thickness plus `pad` of its middle, and beside no more than its width. -1: he stands elsewhere, or the route ends in
// the doorway. Such a walker has no other side for LastPastDoor to measure: a walk straight at a boss carried a leader
// half a yard past the middle of a shut door, and nobody opened it for 2.8 h (dungeons-5 DN3). Whether the shut door
// still holds him is a ray's answer, to this point.
inline int OutOfDoorway(DoorPanel const& panel, DoorPoint walker, std::vector<DoorPoint> const& route, float pad)
{
    bool const thinX = panel.maxX - panel.minX <= panel.maxY - panel.minY;
    float const lo = thinX ? panel.minX : panel.minY;
    float const hi = thinX ? panel.maxX : panel.maxY;
    float const middle = (lo + hi) * 0.5f;
    float const reach = (hi - lo) * 0.5f + pad;
    float const beside = thinX ? walker.y : walker.x;
    if (std::fabs((thinX ? walker.x : walker.y) - middle) > reach ||
        beside < (thinX ? panel.minY : panel.minX) - pad || beside > (thinX ? panel.maxY : panel.maxX) + pad)
        return -1;
    for (std::size_t i = 0; i < route.size(); ++i)
        if (std::fabs((thinX ? route[i].x : route[i].y) - middle) > reach)
            return static_cast<int>(i);
    return -1;
}

// Every search ends as exactly one of these.
enum class Route
{
    Way,       // to the target
    Part,      // to the reachable floor nearest the target, nearer to it than the start
    None,      // no way, and no floor nearer to the target
    OffFloor,  // the start lies on no floor: recovery's case, and no search ran
};

struct Search
{
    bool way = false;            // the search to the target found a way
    bool startOffFloor = false;  // it found no floor under the start
    bool part = false;           // the search for the floor nearest the target, asked only after None, found one
    float startYd = 0.0f;        // the start's distance from the target
    float partEndYd = 0.0f;      // that floor's
};

// `leastYd`: how much nearer the part's end must be. Without it a party at the part's end would be sent on the same
// part again and never told that no way leads on.
inline Route Judge(Search const& search, float leastYd)
{
    if (search.way)
        return Route::Way;
    if (search.startOffFloor)
        return Route::OffFloor;
    return search.part && search.partEndYd + leastYd <= search.startYd ? Route::Part : Route::None;
}

// Where a party joins an authored lane that is only the end of its route (AnchorFlag::SEARCH_TO): the lane's nearest
// anchor within `joinYd` on the map and `heightBand` of height, or `count` when it stands off the lane and searches the
// way to the first anchor. pointAt(i) gives an anchor with x, y and z.
template <class PointAt>
std::size_t JoinLane(float x, float y, float z, std::size_t count, PointAt const& pointAt, float joinYd,
                     float heightBand)
{
    std::size_t nearest = count;
    float best = joinYd * joinYd;
    for (std::size_t i = 0; i < count; ++i)
    {
        auto const& p = pointAt(i);
        float const d = (p.x - x) * (p.x - x) + (p.y - y) * (p.y - y);
        if (d <= best && std::abs(p.z - z) <= heightBand)
        {
            best = d;
            nearest = i;
        }
    }
    return nearest;
}

inline char const* Word(Route route)
{
    switch (route)
    {
        case Route::Way:
            return "way";
        case Route::Part:
            return "part";
        case Route::OffFloor:
            return "off-floor";
        default:
            return "none";
    }
}
}  // namespace DcRouteRules

#endif  // _PLAYERBOT_DCROUTERULES_H
