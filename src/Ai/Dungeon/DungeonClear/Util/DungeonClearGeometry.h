/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DUNGEONCLEARGEOMETRY_H
#define _PLAYERBOT_DUNGEONCLEARGEOMETRY_H

// Shared geometry primitives for dungeon clear.
namespace DungeonClearGeometry
{
    // Plain Euclidean distance helpers (no engine state).
    float Dist2D(float ax, float ay, float bx, float by);
    float Dist3D(float ax, float ay, float az, float bx, float by, float bz);
}

#endif
