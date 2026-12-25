/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcFloorPlace.h"

#include "Ai/Dungeon/DungeonClear/Util/DcFloorRules.h"
#include "MMapMgr.h"          // CORNER_FLOOR_INCLUDE, CORNER_FLOOR_EXCLUDE
#include "Map.h"
#include "PathGenerator.h"    // NAV_* flags, VERTEX_SIZE, INVALID_POLYREF, CORNER_PATH_PLACE_YARDS
#include "Player.h"

dtQueryFilter DcFloorPlace::BotFloor()
{
    dtQueryFilter filter;
    filter.setIncludeFlags(MMAP::CORNER_FLOOR_INCLUDE);
    filter.setExcludeFlags(MMAP::CORNER_FLOOR_EXCLUDE);
    return filter;
}

bool DcFloorPlace::FloorPlace(Player* bot, G3D::Vector3& onFloor)
{
    if (!bot || !bot->IsInWorld() || !bot->GetMap())
        return false;
    dtNavMeshQuery const* const query = bot->GetMap()->GetMapCollisionData().GetMMapData().GetNavMeshQuery();
    if (!query)
        return false;

    // As it stands, with no event's floor closed: a driver under an event's object does stand on the floor
    dtQueryFilter const filter = BotFloor();

    // Detour coordinate order is {y, z, x}.
    float const point[VERTEX_SIZE] = { bot->GetPositionY(), bot->GetPositionZ(), bot->GetPositionX() };
    float extents[VERTEX_SIZE] = { 3.0f, 5.0f, 3.0f };
    float nearest[VERTEX_SIZE] = { 0, 0, 0 };
    for (int box = 0; box < 2; ++box)
    {
        dtPolyRef ref = INVALID_POLYREF;
        if (dtStatusSucceed(query->findNearestPoly(point, extents, &filter, &ref, nearest)) && ref != INVALID_POLYREF)
        {
            if (DcFloorRules::OffFloor(point, nearest, CORNER_PATH_PLACE_YARDS))
                return false;
            onFloor = G3D::Vector3(nearest[2], nearest[0], nearest[1]);
            return true;
        }
        extents[1] = 50.0f;
    }
    return false;
}

bool DcFloorPlace::OffFloor(Player* bot)
{
    // A map without a navmesh has no floor to judge by; a swimmer and a rider are where they are meant to be.
    if (!bot || !bot->IsInWorld() || !bot->GetMap() || bot->GetTransport() || bot->GetVehicle() || bot->IsFalling() ||
        bot->Unit::IsInWater() || !bot->GetMap()->GetMapCollisionData().GetMMapData().GetNavMesh())
        return false;
    G3D::Vector3 onFloor;
    return !FloorPlace(bot, onFloor);
}
