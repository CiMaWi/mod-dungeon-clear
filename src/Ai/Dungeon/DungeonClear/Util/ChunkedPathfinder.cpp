/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "ChunkedPathfinder.h"

#include <atomic>
#include <chrono>

#include "Ai/Dungeon/DungeonClear/Data/DcNavPenaltyRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonClearRouteRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRouteRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunWing.h"
#include "Ai/Dungeon/DungeonClear/Util/NavmeshSnap.h"
#include "DisableMgr.h"
#include "Log.h"
#include "Map.h"
#include "PathGenerator.h"
#include "PerfMonitor.h"
#include "Player.h"

namespace DcRouteSearch
{
// The run's no-go regions as walls of the search (pathing-instances PI4): the way goes round them where another
// way leads, else the core asks again without them.
void SetRunWalls(PathGenerator& gen, Player* bot)
{
    uint32 const mapId = bot->GetMapId();
    std::string const runWing = DcRunWing::FenceWing(bot);
    if (!DcNavPenaltyRegistry::HasVolumes(mapId, runWing))
        return;

    gen.SetWalls([mapId, runWing](float x, float y, float z)
                 { return DcNavPenaltyRegistry::IsInsideRegion(mapId, x, y, z, runWing); });
}

// Whether the generator's points lead somewhere: the points of "no way" are a straight line nobody may walk.
// PATHFIND_NOT_USING_PATH (no mesh, a unit told to ignore it) is the core's straight line, which is walked.
bool IsWay(PathGenerator const& gen)
{
    uint32 const type = gen.GetPathType();
    return (type & PATHFIND_NORMAL) && !(type & PATHFIND_NOPATH) && gen.GetPath().size() >= 2;
}
}

namespace
{
using DcRouteSearch::IsWay;
using DcRouteSearch::SetRunWalls;

// The route's end must lie within this distance of the (snapped) target
// to count as "complete".
constexpr float ARRIVE_RADIUS = 8.0f;

// The arrive radius of a route that ends short of the target.
constexpr float HOP_ARRIVE_RADIUS = 6.0f;

// How much nearer to the target than the bot a route short of it must end.
constexpr float MIN_PART_PROGRESS = 1.5f;

// The height band round the target for a route short of it, in yards.
constexpr float PART_HEIGHT_BAND = 4.0f;

// How near a lane's anchor a party stands on the lane, and the height band there.
constexpr float LANE_JOIN_YD = 12.0f;
constexpr float LANE_HEIGHT_BAND = 6.0f;

// How far off the navmesh a target or an anchor may lie. 25yd accepts a
// point inside a wall without straying into a different room.
constexpr float SNAP_RADIUS = 25.0f;

// The route on a map the core runs WITHOUT pathfinding: one straight segment
// to the target, shaped like an anchored leg (a single-point polyline the
// follower walks straight to). See the call site in Build for why.
ChunkedPathfinder::Result DirectRoute(float tx, float ty, float tz)
{
    ChunkedPathfinder::Result result;
    PathSegment seg;
    seg.ex = tx;
    seg.ey = ty;
    seg.ez = tz;
    seg.arriveRadius = ARRIVE_RADIUS;
    seg.polyline.push_back(G3D::Vector3(tx, ty, tz));
    result.segments.push_back(seg);
    result.reachable = true;
    result.complete = true;
    return result;
}

// A perf monitor row: "dungeon route" (one searched build) and "dungeon reach" (one reachability check). Rows are
// never freed, so the pointer is kept.
void RecordPerf(std::atomic<PerformanceData*>& row, char const* name, uint64 microseconds)
{
    if (!PerfMonitor::IsEnabled())
        return;

    PerformanceData* data = row.load(std::memory_order_acquire);
    if (!data)
    {
        data = PerfMonitor::instance().acquire(PERF_MON_TOTAL, name);
        row.store(data, std::memory_order_release);
    }

    if (data)
        data->Record(microseconds);
}

// One search of the server's for the whole way; where there is none, one more for the reachable floor nearest the
// target, so a party walks the part of the way there is (DcRouteRules).
ChunkedPathfinder::Result SearchRoute(Player* bot, float tx, float ty, float tz)
{
    ChunkedPathfinder::Result result;
    auto const began = std::chrono::steady_clock::now();
    G3D::Vector3 const target(tx, ty, tz);
    G3D::Vector3 const start(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());

    PathGenerator gen(bot);
    SetRunWalls(gen, bot);
    gen.CalculatePath(tx, ty, tz, false);
    uint64 nodes = gen.GetCornerSearch().nodes;

    DcRouteRules::Search search;
    search.way = IsWay(gen);
    search.startOffFloor = (gen.GetPathType() & PATHFIND_FARFROMPOLY_START) != 0;
    if (DcRouteRules::Judge(search, MIN_PART_PROGRESS) == DcRouteRules::Route::None)
    {
        PathRegion region;
        region.centre = target;
        region.greatest = ARRIVE_RADIUS;
        region.below = PART_HEIGHT_BAND;
        region.above = PART_HEIGHT_BAND;
        gen.CalculateRegionPath(start.x, start.y, start.z, region);
        nodes += gen.GetCornerSearch().nodes;
        search.part = IsWay(gen);
        search.startYd = (start - target).length();
        search.partEndYd = search.part ? (gen.GetPath().back() - target).length() : 0.0f;
    }

    DcRouteRules::Route const route = DcRouteRules::Judge(search, MIN_PART_PROGRESS);
    float yards = 0.0f;
    if (route == DcRouteRules::Route::Way || route == DcRouteRules::Route::Part)
    {
        // Without the first point, the bot's own place
        Movement::PointsArray const& points = gen.GetPath();
        for (size_t i = 1; i < points.size(); ++i)
            yards += (points[i] - points[i - 1]).length();

        PathSegment seg;
        seg.polyline.assign(points.begin() + 1, points.end());
        G3D::Vector3 const& last = seg.polyline.back();
        seg.ex = last.x;
        seg.ey = last.y;
        seg.ez = last.z;
        result.complete = route == DcRouteRules::Route::Way && (last - target).length() <= ARRIVE_RADIUS;
        seg.arriveRadius = result.complete ? ARRIVE_RADIUS : HOP_ARRIVE_RADIUS;
        result.segments.push_back(std::move(seg));
        result.reachable = true;
    }
    else if (route == DcRouteRules::Route::OffFloor)
    {
        result.startFarFromPoly = true;
        result.failureReason = "bot off navmesh (start too far from the floor)";
    }
    else
        result.failureReason = "no navigable route";

    uint64 const microseconds =
        uint64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count());
    static std::atomic<PerformanceData*> row{nullptr};
    RecordPerf(row, "dungeon route", microseconds);
    LOG_INFO("playerbots.dungeonclear",
             "[DC:{}] route search: {:.2f} ms, {} nodes, answer={} partial={} ignoredWalls={}, {:.0f}yd on map {} "
             "from ({:.1f}, {:.1f}, {:.1f}) to ({:.1f}, {:.1f}, {:.1f})",
             bot->GetName(), float(microseconds) / 1000.0f, nodes, DcRouteRules::Word(route),
             route == DcRouteRules::Route::Part, result.reachable && gen.GetCornerSearch().ignoredWalls, yards,
             bot->GetMapId(), start.x, start.y, start.z, tx, ty, tz);
    return result;
}
}  // namespace

ChunkedPathfinder::Result ChunkedPathfinder::Build(Player* bot, uint32 mapId, uint32 bossEntry, float tx, float ty,
                                                   float tz)
{
    Result result;
    if (!bot || !bot->IsInWorld())
    {
        result.failureReason = "no bot in world";
        return result;
    }

    Map* map = bot->GetMap();
    if (!map)
    {
        result.failureReason = "no map";
        return result;
    }

    // NO NAVMESH TO ROUTE ON. The core switches pathfinding off outright for Eye
    // of Eternity and both Trials (DisableMgr::IsPathfindingEnabled), so their
    // navmesh never loads a single tile: every search answers "bot off
    // navmesh", and Advance's FARFROMPOLY nudge then probes with PathGenerator —
    // which on such a map answers every probe with a straight shortcut, so each
    // nudge walked the tank another 5yd along +X. tr-20260910-233100-1: 23s of
    // nudges between the Argent champion and the Black Knight marched the whole
    // party out through the Trial of the Champion arena's north side. The core
    // moves every unit on these maps in a straight line; route the same way.
    if (!DisableMgr::IsPathfindingEnabled(map))
        return DirectRoute(tx, ty, tz);

    // Snap the target so its position is guaranteed on-mesh. The boss list
    // values already snap, but Build() is also called for other targets, with
    // whatever place the caller has. A snap that fails leaves the place as it
    // is: the search then says that no way leads there.
    NavmeshSnap::Result const snappedTarget = NavmeshSnap::Snap(map, tx, ty, tz, SNAP_RADIUS);
    if (snappedTarget.ok)
    {
        tx = snappedTarget.x;
        ty = snappedTarget.y;
        tz = snappedTarget.z;
    }

    // Anchor route fast-path: trust the hand-tuned data, walk anchors in
    // order. Each anchor is snapped to the navmesh before we hand it off;
    // anchors that won't snap are dropped with a log so the route author
    // sees the typo at server start instead of getting a silent stall.
    if (bossEntry)
    {
        Difficulty const difficulty = map->GetDifficulty();
        if (std::vector<WaypointHint> const* hints = DungeonClearRouteRegistry::Get(mapId, difficulty, bossEntry))
        {
            for (WaypointHint const& h : *hints)
            {
                NavmeshSnap::Result const snapped = NavmeshSnap::Snap(map, h.x, h.y, h.z, SNAP_RADIUS);
                if (!snapped.ok)
                {
                    // Off-mesh anchor → drop it. Pathing to the boss still
                    // works via the next anchor (or the search below if
                    // every anchor is bad).
                    LOG_ERROR("playerbots",
                              "[dungeon-clear] Anchor for map {} boss {} at ({:.1f}, {:.1f}, {:.1f}) "
                              "is off the navmesh; dropping. Edit the override route or widen "
                              "SNAP_RADIUS.",
                              mapId, bossEntry, h.x, h.y, h.z);
                    continue;
                }
                PathSegment seg;
                seg.ex = snapped.x;
                seg.ey = snapped.y;
                seg.ez = snapped.z;
                seg.arriveRadius = h.arriveRadius;
                seg.anchored = true;
                seg.jumpDown = HasFlag(h.flags, AnchorFlag::JUMP_DOWN);
                seg.jumpGap = HasFlag(h.flags, AnchorFlag::JUMP_GAP);
                seg.doorGoEntry = HasFlag(h.flags, AnchorFlag::DOOR_AHEAD) ? h.doorGoEntry : 0u;
                // Anchored segments collapse to a single polyline point —
                // no PathGenerator ran for this leg. The follower walks
                // straight to the anchor.
                seg.polyline.push_back(G3D::Vector3(snapped.x, snapped.y, snapped.z));
                result.segments.push_back(seg);
            }
            // A lane is the route's end only: off it, the way to its first anchor
            // is searched, and where none leads there the lane is of no use.
            if (!result.segments.empty() && HasFlag(hints->front().flags, AnchorFlag::SEARCH_TO))
            {
                std::vector<PathSegment> lane = std::move(result.segments);
                result.segments.clear();
                std::size_t const join = DcRouteRules::JoinLane(
                    bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), lane.size(),
                    [&lane](std::size_t i) { return lane[i].polyline.front(); }, LANE_JOIN_YD, LANE_HEIGHT_BAND);
                if (join < lane.size())
                    result.segments.assign(lane.begin() + join, lane.end());
                else if (Result way = SearchRoute(bot, lane[0].ex, lane[0].ey, lane[0].ez); way.complete)
                {
                    result.segments = std::move(way.segments);
                    result.segments.insert(result.segments.end(), lane.begin(), lane.end());
                }
            }
            // If every anchor was off-mesh the route is unusable — fall
            // through to the search below.
            if (!result.segments.empty())
            {
                PathSegment goal;
                goal.ex = tx;
                goal.ey = ty;
                goal.ez = tz;
                goal.arriveRadius = ARRIVE_RADIUS;
                goal.polyline.push_back(G3D::Vector3(tx, ty, tz));
                result.segments.push_back(goal);
                result.reachable = true;
                result.complete = true;
                return result;
            }
        }
    }

    return SearchRoute(bot, tx, ty, tz);
}

bool ChunkedPathfinder::IsReachable(Player* bot, float tx, float ty, float tz)
{
    return YardsTo(bot, tx, ty, tz) >= 0.0f;
}

float ChunkedPathfinder::YardsTo(Player* bot, float tx, float ty, float tz)
{
    if (!bot || !bot->IsInWorld())
        return -1.0f;

    // The status of Build's first search alone: a way short of the target does not make it reachable.
    static std::atomic<PerformanceData*> row{nullptr};
    auto const began = std::chrono::steady_clock::now();
    PathGenerator gen(bot);
    SetRunWalls(gen, bot);
    gen.CalculatePath(tx, ty, tz, false);
    RecordPerf(row, "dungeon reach", static_cast<uint64>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - began).count()));
    return IsWay(gen) ? gen.getPathLength() : -1.0f;
}
