/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Route probe for The Black Morass (map 269) portal-grounds sweep, the "Clear the
// portal grounds" event: the server's search must take every authored hop, and
// the walk on to the Defend Medivh hold point, all the way to its target.
//
// Not a committed regression (needs client-derived mmaps): GTEST_SKIPs unless
// DC_PROBE_MMAPS names a dir containing mmaps/ for map 269.
//
//   DC_PROBE_MMAPS=/home/jared/azerothcore/env/dist/bin \
//     ./dungeon_clear_tests --gtest_filter='BlackMorassRouteProbe.*'

#include "gtest/gtest.h"
#include "NavHarness.h"

#include "MapDefines.h"

#include <cstdio>
#include <cstdlib>
#include <memory>

namespace
{
    constexpr uint32 MAP_BM = 269;

    // Mirrors BlackMorassEvents.cpp (anonymous there).
    constexpr float P1[3]     = { -2030.83f, 7024.94f, 23.07f };
    constexpr float P2[3]     = { -1961.73f, 7029.53f, 21.81f };
    constexpr float P3[3]     = { -1887.70f, 7106.56f, 22.05f };
    constexpr float P4[3]     = { -1930.91f, 7183.60f, 23.01f };
    constexpr float FORD_N[3] = { -1951.77f, 7114.77f, 19.27f };
    constexpr float FORD_S[3] = { -1954.31f, 7082.87f, 19.68f };
    constexpr float HOLD[3]   = { -2014.4f, 7114.6f, 22.8f };
}

namespace
{
    void Hop(dtNavMesh const* mesh, char const* label, float const* a, float const* b)
    {
        DcNavHarness::RouteResult const r =
            DcNavHarness::Route(mesh, MAP_BM, a[0], a[1], a[2], b[0], b[1], b[2]);
        std::printf("  [%s] reachable=%d complete=%d len2d=%.1f %s\n", label, r.reachable, r.corridorComplete,
                    r.routeLength2d, r.failureReason.c_str());
        EXPECT_TRUE(r.reachable && r.corridorComplete) << label;
    }
}

TEST(BlackMorassRouteProbe, PortalSweepHopsArriveByTheServersSearch)
{
    char const* dir = std::getenv("DC_PROBE_MMAPS");
    if (!dir || !*dir)
        GTEST_SKIP() << "set DC_PROBE_MMAPS to a dir containing mmaps/ for map 269";
    std::shared_ptr<dtNavMesh> const mesh = DcNavHarness::LoadMap(dir, MAP_BM);
    ASSERT_TRUE(mesh) << "no mmaps for map 269 under " << dir;

    Hop(mesh.get(), "P3 -> P4", P3, P4);
    Hop(mesh.get(), "P4 -> ford N", P4, FORD_N);
    Hop(mesh.get(), "ford N -> ford S", FORD_N, FORD_S);
    Hop(mesh.get(), "ford S -> P2", FORD_S, P2);
    Hop(mesh.get(), "P2 -> P1", P2, P1);
    Hop(mesh.get(), "P1 -> hold", P1, HOLD);
}
