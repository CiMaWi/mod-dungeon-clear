/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWAYPULL_H
#define _PLAYERBOT_DCWAYPULL_H

class AiObjectContext;
class PlayerbotAI;

// The game side of DcWayPullRules.h: a creature in the driver's way is its next pull (pathing-instances PI1)
namespace DcWayPull
{
    // Each rung that walks the leader calls it before it picks its target (advance, the pull, every EngageDirect): a
    // blocked walk's answer is taken and decided, and the creatures kept are named to the movement layer again. O(kept)
    void Step(PlayerbotAI* botAI, AiObjectContext* context);
}  // namespace DcWayPull

#endif
