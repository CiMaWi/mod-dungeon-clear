/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWALKGOALCOMPAT_H
#define _PLAYERBOT_DCWALKGOALCOMPAT_H

#include <vector>

#include "ObjectGuid.h"
#include "PlayerbotAI.h"

// The movement layer of the CiMaWi fork (Steering) takes the creature a walk goes to fight by name, so the walk does
// not go round it, wait for it or hold the bot off at its aggro reach. Upstream-shaped playerbots have no Steering,
// and the call is then nothing.
#if __has_include("Ai/Steering/Steering.h")
#include "Ai/Steering/Steering.h"
#define DC_HAS_WALK_GOAL 1
#endif

namespace DcWalkGoal
{
    // Renewed on every tick the leader walks at the boss; the stamp lapses by itself (about 2 s), so nothing clears it
    inline void Note(PlayerbotAI* botAI, ObjectGuid goal)
    {
#ifdef DC_HAS_WALK_GOAL
        Steering::NoteWalkGoal(botAI, goal);
#else
        (void)botAI;
        (void)goal;
#endif
    }

    // A creature beside that one, named until it is dead or gone: one that blocked the walk (DcWayPull)
    inline void NoteBeside(PlayerbotAI* botAI, ObjectGuid unit)
    {
#ifdef DC_HAS_WALK_GOAL
        Steering::NoteWalkBeside(botAI, unit);
#else
        (void)botAI;
        (void)unit;
#endif
    }

    // Whether the movement layer held the walk before creatures it found no way round (`by`): true once per hold, which
    // then ends
    inline bool TakeBlocked(PlayerbotAI* botAI, std::vector<ObjectGuid>& by)
    {
#ifdef DC_HAS_WALK_GOAL
        return Steering::TakeBlocked(botAI, &by);
#else
        (void)botAI;
        (void)by;
        return false;
#endif
    }
}

#endif
