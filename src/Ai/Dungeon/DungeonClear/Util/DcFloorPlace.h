/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCFLOORPLACE_H
#define _PLAYERBOT_DCFLOORPLACE_H

#include "DetourNavMeshQuery.h"    // dtQueryFilter
#include "G3D/Vector3.h"

class Player;

// Where a bot stands against the floor (pathing-instances PI2). Map thread only.
namespace DcFloorPlace
{
    // The floor the bots walk, by the core's constants. A search that must not cross what a running game event closes
    // wraps it in Acore::EventFloor::Filter.
    dtQueryFilter BotFloor();

    // The point of the navmesh under a bot, within the core's place bound (CORNER_PATH_PLACE_YARDS); false when there
    // is none.
    bool FloorPlace(Player* bot, G3D::Vector3& onFloor);

    // The bot stands off the floor, so no move can start there. False on a map without a navmesh, on a transport or
    // vehicle, in any liquid and in a fall.
    bool OffFloor(Player* bot);
}

#endif  // _PLAYERBOT_DCFLOORPLACE_H
