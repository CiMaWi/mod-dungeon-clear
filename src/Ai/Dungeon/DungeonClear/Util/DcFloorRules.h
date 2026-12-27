/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCFLOORRULES_H
#define _PLAYERBOT_DCFLOORRULES_H

// Whether a position lies off the floor (pathing-instances PI2). Pure and worker-safe: no game state.
namespace DcFloorRules
{
    // `point` further than `bound` yards from `onPoly`, its nearest point on the navmesh. The callers pass the core's
    // CORNER_PATH_PLACE_YARDS: beyond it the corner search takes no start there, so a route from it is refused.
    // Both points in one axis order (world or Detour).
    inline bool OffFloor(float const* point, float const* onPoly, float bound)
    {
        float const dx = point[0] - onPoly[0];
        float const dy = point[1] - onPoly[1];
        float const dz = point[2] - onPoly[2];
        return dx * dx + dy * dy + dz * dz > bound * bound;
    }

    // What a driver does whose route starts off the floor, by the route's answer (pathing-3 PD1).
    enum class StepBack
    {
        None,      // nothing to do here: he swims, or stalls
        AskAgain,  // floor is under him: the answer is old
        GoBack     // back to his own last place on the floor
    };

    inline StepBack ChooseStepBack(bool floorUnder, bool mayGoBack)
    {
        if (floorUnder)
            return StepBack::AskAgain;
        return mayGoBack ? StepBack::GoBack : StepBack::None;
    }
}

#endif  // _PLAYERBOT_DCFLOORRULES_H
