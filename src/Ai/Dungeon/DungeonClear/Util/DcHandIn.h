/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCHANDIN_H
#define _PLAYERBOT_DCHANDIN_H

#include "Define.h"
#include "Ai/Dungeon/DungeonClear/Util/DcHandInRules.h"

class AiObjectContext;
class Player;

// The game side of quests handed in during a run (dungeons WD28; the rule in DcHandInRules.h). Every member keeps its
// DcHandInRules::State in its own context (DcKey::HandIn): the run's owner stamps its point there, each member makes
// its plan from it on its own thread, and the owner reads the members' plans as it reads their loot flags (one map).
namespace DcHandIn
{
    // The run's owner, as its driver begins its next point: a fresh point at its position
    void BeginPoint(Player* owner, AiObjectContext* context);

    // The member's plan, made again when the owner's point is newer than the one it was made for: its quests complete
    // with an ender inside (DungeonQuests::EndersInside), each measured from the point. O(1) between points
    DcHandInRules::Plan& Refresh(Player* bot, AiObjectContext* context, Player* owner);

    // The tunings, by the run's settings (DungeonClear.HandInBoundYards, DungeonClear.HandInWaitSeconds)
    float BoundYards(Player* bot);
    uint32 WaitMs(Player* bot);

    // Whether the party waits for this bot member: a quest picked and its window open
    bool Waiting(Player* member);
}  // namespace DcHandIn

#endif
