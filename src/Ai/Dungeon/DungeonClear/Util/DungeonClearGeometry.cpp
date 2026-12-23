/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DungeonClearGeometry.h"

#include <cmath>

namespace DungeonClearGeometry
{
    float Dist2D(float ax, float ay, float bx, float by)
    {
        float const dx = bx - ax;
        float const dy = by - ay;
        return std::sqrt(dx * dx + dy * dy);
    }

    float Dist3D(float ax, float ay, float az, float bx, float by, float bz)
    {
        float const dx = bx - ax;
        float const dy = by - ay;
        float const dz = bz - az;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
}
