/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Navmesh probe for every ClearRadius step: its centre lies on the floor. The step is judged from its centre alone
// (DC_EVENT_CLEAR_JUDGE_RADIUS), so a leader that chased a creature away has to walk back there, and the core places
// no walk whose end is more than 1 yd beside the mesh. A centre in a hole of the floor lets the step run into its
// timeout, twice (dungeons-4 WJL1).
//
// Not a committed regression: reads the FULL mmaps dir from env DC_PROBE_MMAPS and GTEST_SKIPs when unset, same
// contract as the route probes.

#include <cstdlib>
#include <map>
#include <memory>

#include "Ai/Dungeon/DungeonClear/Data/DungeonEventRegistry.h"
#include "DetourNavMesh.h"
#include "NavHarness.h"
#include "gtest/gtest.h"

namespace
{
constexpr float PLACE_YARDS = 1.0f;  // across: StraightStep.h of the core
constexpr float FLOOR_YARDS = 5.0f;  // up and down: the bots' own search box
}  // namespace

TEST(SweepCentreProbe, EveryCentreLiesOnTheFloor)
{
    char const* dir = std::getenv("DC_PROBE_MMAPS");
    if (!dir || !*dir)
        GTEST_SKIP() << "DC_PROBE_MMAPS is not set";

    std::map<uint32, std::shared_ptr<dtNavMesh>> meshes;
    std::size_t asked = 0;
    for (DungeonEvent const& ev : DungeonEventRegistry::AllEvents())
        for (EventStep const& step : ev.steps)
        {
            if (step.kind != EventStepKind::ClearRadius)
                continue;
            if (!meshes.contains(ev.mapId))
                meshes[ev.mapId] = DcNavHarness::LoadMap(dir, ev.mapId);
            dtNavMesh const* const mesh = meshes[ev.mapId].get();
            ASSERT_NE(mesh, nullptr) << "no mesh for map " << ev.mapId;
            ++asked;
            G3D::Vector3 at;
            EXPECT_TRUE(DcNavHarness::NearestPoint(mesh, step.x, step.y, step.z, PLACE_YARDS, FLOOR_YARDS, at))
                << "map " << ev.mapId << " event " << ev.id << " '" << ev.name << "': no floor at (" << step.x << ", "
                << step.y << ", " << step.z << ")";
        }
    EXPECT_GT(asked, 20u);
}
