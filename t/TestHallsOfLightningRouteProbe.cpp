/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Certification probe for the hand-authored Halls of Lightning (map 602) route
// through the Slag Furnace, General Bjarngrim -> Volkhan.
//
// WHY THIS IS A GATE AND NOT A NICETY. Map 602's mmtiles carry flat sheets far
// below the dungeon — a continuous surface at z ~ -1.9 and another at z ~ -13.9
// under essentially the whole footprint — so it is in the flat-grid-height family
// ([[ac-map601-flat-gridheight-zero]]) and an anchor written from a script
// literal rather than from a probed surface resolves tens of yards underground.
// The open centre of Bjarngrim's ring has NO dungeon floor at all: the column at
// (1330, 30) returns 143.02, -1.88, -13.88 and nothing else.
//
// The suite also PRINTS the routed polylines for all four legs. That is
// deliberate: this is the tool the anchors were authored with (route the leg,
// decimate the polyline — [[dc-navharness-prints-the-route]]), so an mmaps regen
// that moves the corridor is re-authored the same way instead of by hand.
//
// Not a committed regression: reads the FULL (unsliced) mmaps dir from env
// DC_PROBE_MMAPS and GTEST_SKIPs when unset, same contract as the Azjol-Nerub,
// Blackwing Lair, Mechanar and Ramparts probes.
//
//   DC_PROBE_MMAPS=/home/jared/azerothcore/env/dist/bin \
//     ./dungeon_clear_tests --gtest_filter='HallsOfLightningRouteProbe.*'

#include "gtest/gtest.h"
#include "NavHarness.h"

#include "MapDefines.h"

#include "Ai/Dungeon/DungeonClear/Data/DungeonClearRouteRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonEventTables.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace
{
    using namespace DcHallsOfLightning;

    // The five fixed points the four legs run between. Boss coordinates are the
    // live `creature` rows; the entrance is DcTestDungeonRegistry's map-602 row,
    // i.e. the areatrigger_teleport target a walked-in party lands on.
    struct Pt { float x, y, z; char const* name; };

    constexpr Pt ENTRANCE  = { 1331.47f,  259.62f, 53.40f, "entrance"  };
    constexpr Pt BJARNGRIM = { 1262.00f,  -26.90f, 33.50f, "Bjarngrim" };
    constexpr Pt VOLKHAN   = { 1332.38f, -102.08f, 56.80f, "Volkhan"   };
    constexpr Pt IONAR     = { 1081.99f, -261.81f, 61.29f, "Ionar"     };
    constexpr Pt LOKEN     = { 1186.47f,   33.83f, 60.81f, "Loken"     };

    // Snap box for the on-mesh assertion. Horizontal stays tight so a miss means
    // "this anchor is not standing anywhere near here", not "something was found
    // across the pit"; vertical covers the ordinary float between an authored z
    // and the mesh surface under it without reaching either of the under-map
    // sheets, the nearest of which is 25yd below the pit floor.
    constexpr float SNAP_H = 4.0f;
    constexpr float SNAP_V = 4.0f;

    // How far the mesh may move an authored anchor before it stops being an
    // authored anchor. A couple of yards is ordinary detail-mesh float; more than
    // that and the point was written somewhere the party cannot stand.
    constexpr float SNAP_TOLERANCE = 2.5f;

    // THE TRAPDOOR TEST. Nothing on the walked route belongs below this: the pit
    // floor, the lowest ground the party ever stands on, probes at z 23.88, and
    // the flanking floor at 20.18. Anything under 15 is one of the two
    // under-map sheets.
    constexpr float TRAPDOOR_Z = 15.0f;

    // The crossing's routed 2D length, pinned in a band. The measured
    // Bjarngrim -> Volkhan corridor is 395.4yd; a regen that reroutes the leg
    // moves this by tens of yards and must trip red rather than silently changing
    // what the transit crosses.
    constexpr float LEG_B_MIN_2D = 330.0f;
    constexpr float LEG_B_MAX_2D = 470.0f;

    // Largest vertical step between consecutive corridor points that is still a
    // WALK. The measured leg is 2.54. Anything above this is a ledge the party
    // would have to fall down, and this route has none.
    constexpr float MAX_STEP_Z = 6.0f;

    std::shared_ptr<dtNavMesh> LoadOrSkipReason(std::string& why)
    {
        char const* dir = std::getenv("DC_PROBE_MMAPS");
        if (!dir || !*dir)
        {
            why = "set DC_PROBE_MMAPS to a dir containing mmaps/ for map 602";
            return nullptr;
        }
        std::shared_ptr<dtNavMesh> mesh = DcNavHarness::LoadMap(dir, MAP_ID);
        if (!mesh)
            why = std::string("no map-602 navmesh under ") + dir + "/mmaps";
        return mesh;
    }

    std::vector<WaypointHint> const* Route()
    {
        return DungeonClearRouteRegistry::Get(MAP_ID, DUNGEON_DIFFICULTY_NORMAL, NPC_VOLKHAN);
    }

    // Route a leg and print its polyline. The printing IS the authoring tool.
    DcNavHarness::RouteResult PrintLeg(dtNavMesh const* mesh, Pt const& a, Pt const& b)
    {
        DcNavHarness::RouteResult const r =
            DcNavHarness::Route(mesh, MAP_ID, a.x, a.y, a.z, b.x, b.y, b.z);
        std::printf("\n=== Halls of Lightning (602): %s -> %s ===\n", a.name, b.name);
        std::printf("  reachable=%d complete=%d pts=%u len2d=%.1f maxStepZ=%.2f %s\n",
                    r.reachable, r.corridorComplete, r.pointCount, r.routeLength2d,
                    r.maxStepZ, r.failureReason.c_str());
        for (std::size_t i = 0; i < r.points.size(); ++i)
            std::printf("  [pt %3zu] %9.2ff, %9.2ff, %7.2ff\n",
                        i, r.points[i].x, r.points[i].y, r.points[i].z);
        return r;
    }

    // Whether the surface at this point is liquid: a liquid poly in the same
    // column at the same height. The generator meshes liquid at its surface.
    bool OnLiquid(dtNavMesh const* mesh, float x, float y, float z)
    {
        G3D::Vector3 liquid;
        return DcNavHarness::NearestPoint(mesh, x, y, z, 0.3f, 1.0f, liquid, NAV_MAGMA | NAV_SLIME) &&
               std::hypot(liquid.x - x, liquid.y - y) < 0.05f && std::fabs(liquid.z - z) < 1.0f;
    }
}

// Every authored anchor must be somewhere a bot can actually stand — and, on this
// map, somewhere ABOVE the trapdoor.
TEST(HallsOfLightningRouteProbe, EveryAnchorIsOnTheMeshAndAboveTheTrapdoor)
{
    std::string why;
    std::shared_ptr<dtNavMesh> mesh = LoadOrSkipReason(why);
    if (!mesh)
        GTEST_SKIP() << why;

    std::vector<WaypointHint> const* route = Route();
    ASSERT_NE(route, nullptr) << "no authored Bjarngrim -> Volkhan route on map 602";
    ASSERT_GT(route->size(), TRANSIT_END_ANCHOR_INDEX);

    std::printf("=== Halls of Lightning (602) route — anchor snap ===\n");
    for (std::size_t i = 0; i < route->size(); ++i)
    {
        WaypointHint const& h = (*route)[i];
        char const* what = (i == TRANSIT_STAGE_ANCHOR_INDEX) ? "staging"
                         : (i == TRANSIT_END_ANCHOR_INDEX)   ? "mid ledge"
                         : (i == 0)                          ? "Bjarngrim"
                         : (i + 1 == route->size())          ? "Volkhan"
                         : (i > TRANSIT_STAGE_ANCHOR_INDEX && i < TRANSIT_END_ANCHOR_INDEX)
                               ? "crossing"
                               : "anchor";

        G3D::Vector3 snapped;
        bool const ok =
            DcNavHarness::NearestPoint(mesh.get(), h.x, h.y, h.z, SNAP_H, SNAP_V, snapped);
        float const delta =
            ok ? std::sqrt((snapped.x - h.x) * (snapped.x - h.x) +
                           (snapped.y - h.y) * (snapped.y - h.y) +
                           (snapped.z - h.z) * (snapped.z - h.z))
               : -1.0f;

        std::printf("  [%-9s %2zu] (%8.2f, %9.2f, %6.2f)  ->  ", what, i, h.x, h.y, h.z);
        if (ok)
            std::printf("(%8.2f, %9.2f, %6.2f)  d=%.2f\n", snapped.x, snapped.y, snapped.z, delta);
        else
            std::printf("OFF MESH\n");

        EXPECT_TRUE(ok) << what << " " << i << " at (" << h.x << ", " << h.y << ", " << h.z
                        << ") is off the navmesh — the transit would walk the party into geometry";
        EXPECT_GT(h.z, TRAPDOOR_Z)
            << "anchor " << i << " is authored at z " << h.z
            << ", below the dungeon — that is one of map 602's under-map sheets";
        if (ok)
        {
            EXPECT_LT(delta, SNAP_TOLERANCE)
                << what << " " << i << " snapped " << delta
                << "yd — it is not standing where it was authored";
            EXPECT_GT(snapped.z, TRAPDOOR_Z)
                << "anchor " << i << " SNAPS to z " << snapped.z << " — the trapdoor";
        }
    }
    std::printf("====================================================\n");
}

// The crossing has to be one continuous corridor from the staging point to the
// mid ledge, with no ledge in it and a length that has not moved.
TEST(HallsOfLightningRouteProbe, TheStagingPointRoutesToTheMidLedge)
{
    std::string why;
    std::shared_ptr<dtNavMesh> mesh = LoadOrSkipReason(why);
    if (!mesh)
        GTEST_SKIP() << why;

    DcNavHarness::RouteResult const r =
        DcNavHarness::Route(mesh.get(), MAP_ID,
                            TRANSIT_STAGE_X, TRANSIT_STAGE_Y, TRANSIT_STAGE_Z,
                            TRANSIT_END_X, TRANSIT_END_Y, TRANSIT_END_Z);

    std::printf("=== Halls of Lightning (602) slag furnace corridor ===\n");
    std::printf("  reachable=%d complete=%d pts=%u len2d=%.1f maxStepZ=%.2f %s\n",
                r.reachable, r.corridorComplete, r.pointCount, r.routeLength2d,
                r.maxStepZ, r.failureReason.c_str());
    for (std::size_t i = 0; i < r.points.size(); ++i)
        std::printf("  [pt %3zu] %9.2ff, %9.2ff, %7.2ff\n",
                    i, r.points[i].x, r.points[i].y, r.points[i].z);
    std::printf("======================================================\n");

    EXPECT_TRUE(r.reachable) << "the staging point cannot path to the mid ledge at all";
    EXPECT_TRUE(r.corridorComplete)
        << "the corridor stops short of the mid ledge — the crossing would end in the pit";
    EXPECT_LT(r.maxStepZ, MAX_STEP_Z)
        << "the corridor contains a " << r.maxStepZ << "yd vertical step — that is a ledge";
    for (auto const& p : r.points)
        EXPECT_GT(p.z, TRAPDOOR_Z) << "the corridor drops to z " << p.z << " — the trapdoor";
}

// THE WHOLE LEG, end to end, plus the other three. The row has to be one
// continuous corridor from Bjarngrim to Volkhan — two certified halves that do
// not JOIN are still a party standing at a wall — and the three legs DC does not
// author still have to be walkable, because nothing else checks them.
TEST(HallsOfLightningRouteProbe, TheFourLegsAreOneContinuousDungeon)
{
    std::string why;
    std::shared_ptr<dtNavMesh> mesh = LoadOrSkipReason(why);
    if (!mesh)
        GTEST_SKIP() << why;

    DcNavHarness::RouteResult const a = PrintLeg(mesh.get(), ENTRANCE, BJARNGRIM);
    DcNavHarness::RouteResult const b = PrintLeg(mesh.get(), BJARNGRIM, VOLKHAN);
    DcNavHarness::RouteResult const c = PrintLeg(mesh.get(), VOLKHAN, IONAR);
    DcNavHarness::RouteResult const d = PrintLeg(mesh.get(), IONAR, LOKEN);
    std::printf("\n");

    for (auto const* leg : { &a, &b, &c, &d })
    {
        EXPECT_TRUE(leg->reachable);
        EXPECT_TRUE(leg->corridorComplete);
        EXPECT_LT(leg->maxStepZ, MAX_STEP_Z);
    }

    // Only leg B is authored, so only leg B's length is pinned.
    EXPECT_GT(b.routeLength2d, LEG_B_MIN_2D);
    EXPECT_LT(b.routeLength2d, LEG_B_MAX_2D)
        << "the Bjarngrim -> Volkhan corridor has been rerouted (" << b.routeLength2d
        << "yd) — re-author the anchors from the polyline printed above";
}

// The authored anchors must be DRY: the pit holds lava, and its surface is mesh.
TEST(HallsOfLightningRouteProbe, EveryCrossingAnchorStandsOnDryGround)
{
    std::string why;
    std::shared_ptr<dtNavMesh> mesh = LoadOrSkipReason(why);
    if (!mesh)
        GTEST_SKIP() << why;

    std::vector<WaypointHint> const* route = Route();
    ASSERT_NE(route, nullptr);

    // CONTROL FIRST: the lava at the pit's west edge MUST read as liquid, or the
    // probe is not measuring liquid and every assertion below is worthless.
    G3D::Vector3 lava;
    ASSERT_TRUE(DcNavHarness::NearestPoint(mesh.get(), 1278.0f, -140.0f, 20.18f, 2.0f, 1.0f, lava,
                                           NAV_MAGMA | NAV_SLIME) &&
                OnLiquid(mesh.get(), lava.x, lava.y, lava.z))
        << "the west edge of the pit reads as dry ground: either the mesh changed or this "
           "probe is no longer measuring liquid";

    for (std::size_t i = 0; i < route->size(); ++i)
    {
        WaypointHint const& h = (*route)[i];
        EXPECT_FALSE(OnLiquid(mesh.get(), h.x, h.y, h.z))
            << "anchor " << i << " at (" << h.x << ", " << h.y << ", " << h.z << ") stands on liquid";
    }
}
