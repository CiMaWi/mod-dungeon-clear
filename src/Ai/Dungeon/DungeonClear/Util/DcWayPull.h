/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWAYPULL_H
#define _PLAYERBOT_DCWAYPULL_H

#include "Define.h"

class AiObjectContext;
class ObjectGuid;
class Player;
class PlayerbotAI;
class Unit;

// The game side of DcWayPullRules.h: a creature in the driver's way is its next pull (pathing-instances PI1)
namespace DcWayPull
{
    // Each rung that walks the leader calls it before it picks its target (advance, the pull, every EngageDirect): a
    // blocked walk's answer is taken and decided, and the creatures kept are named to the movement layer again. O(kept)
    void Step(PlayerbotAI* botAI, AiObjectContext* context);

    // After a walk's accepted order (DcMoveTo, and every glide of DC's through NoteGlide): a bot that drives, one that
    // ran Step within kDriverAsksMs, hears whether the movement layer finds no way round for it. Another member's
    // give-up is nobody's. O(1)
    void Heard(PlayerbotAI* botAI);
    inline constexpr uint32 kDriverAsksMs = 60000;

    // The walk-in the movement layer leads for the leader (DcWalkHoldRules): its target, alive and still to be fought,
    // renewed for the layer and for Advance's yield; nullptr where none is led. One whose target is gone is ended
    Unit* LedTarget(PlayerbotAI* botAI, AiObjectContext* context);

    // One look at the leader's walk, to a creature or (nullptr) along the route to the next boss. True: the movement
    // layer led it and its way grew too long; it is ended, a creature set aside and the one the layer went round named
    bool EndGrownWalk(PlayerbotAI* botAI, AiObjectContext* context, Unit* target);

    // Given up a short while ago near here: not to be chosen while its picker has another
    bool IsSetAside(Player* bot, AiObjectContext* context, ObjectGuid target);

    // A target is given up from here
    void SetAside(PlayerbotAI* botAI, AiObjectContext* context, ObjectGuid target);
}  // namespace DcWayPull

#endif
