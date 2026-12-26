/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_CHUNKEDPATHFINDER_H
#define _PLAYERBOT_CHUNKEDPATHFINDER_H

#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Data/WaypointHint.h"
#include "Common.h"
#include "G3D/Vector3.h"

class PathGenerator;
class Player;

// One leg of the planned route. Either an anchor lifted from a registered
// route (anchored = true, hint carries flags and door entry) or the whole way
// of one search (anchored = false).
//
// `arriveRadius` is the distance at which Advance considers the segment
// resolved and moves on to the next.
//
// `polyline` is the way's points at most 4yd apart, without the bot's own
// place at its start. For anchored segments it's a single point: the snapped
// anchor itself. The follower in Advance walks this point-by-point.
struct PathSegment
{
    float ex{0.0f}, ey{0.0f}, ez{0.0f};
    float arriveRadius{6.0f};
    bool anchored{false};
    bool jumpDown{false};  // populated from anchor flag in phase 1; geometry heuristic added later
    bool jumpGap{false};
    uint32 doorGoEntry{0};
    std::vector<G3D::Vector3> polyline;
};

// The one builder of dungeon routes, on the map's thread. Build() is, in this
// order: the straight line on a map without path finding, the boss's
// registered anchor route, else one search of the server's (PathGenerator, any
// length) with the run's no-go regions (DcNavPenaltyRegistry) as walls. Where
// no way leads to the target it is the way to the reachable floor nearest it
// (reachable, not complete), if that brings the party nearer (DcRouteRules).
//
// IsReachable() is whether that search finds a way to the target: no part of
// one counts.
class ChunkedPathfinder
{
public:
    struct Result
    {
        bool reachable{false};
        bool complete{false};          // true iff the last segment endpoint is within arriveRadius of the target
        bool startFarFromPoly{false};  // bot itself is off the navmesh — recovery candidate
        std::vector<PathSegment> segments;
        std::string failureReason;  // populated when reachable == false; empty otherwise
    };

    // The route from the bot's place. bossEntry is used only for the
    // route-registry lookup; 0 forces the search (for targets that are no boss).
    static Result Build(Player* bot, uint32 mapId, uint32 bossEntry, float tx, float ty, float tz);

    // Costs a search as Build does, without the route's points.
    static bool IsReachable(Player* bot, float tx, float ty, float tz);

    // The same search: the way's length in yards, negative where there is none.
    static float YardsTo(Player* bot, float tx, float ty, float tz);
};

// What a caller of the server's PathGenerator outside Build shares with it.
namespace DcRouteSearch
{
    // The run's no-go regions as walls of the search.
    void SetRunWalls(PathGenerator& gen, Player* bot);
    // Whether the generator's points lead somewhere.
    bool IsWay(PathGenerator const& gen);
}

#endif
