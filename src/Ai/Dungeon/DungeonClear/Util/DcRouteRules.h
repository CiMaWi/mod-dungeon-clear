/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCROUTERULES_H
#define _PLAYERBOT_DCROUTERULES_H

// What a dungeon route search's answers amount to (pathing-instances PI5). Pure: no game state.
namespace DcRouteRules
{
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
