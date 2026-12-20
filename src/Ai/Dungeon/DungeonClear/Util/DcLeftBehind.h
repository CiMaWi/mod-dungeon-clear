/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCLEFTBEHIND_H
#define _PLAYERBOT_DCLEFTBEHIND_H

#include <cstdint>

#include "Ai/Dungeon/DungeonClear/Util/DcPartyState.h"

class AiObjectContext;
class Player;
class PlayerbotAI;
struct Position;

// A MEMBER LEFT BEHIND (dungeons WD20): the leader's glue for DcLeftBehindRules. The leader's wait owns it: the
// advance calls OnWait each tick it yields on the party gate and OnReady when the gate passes; the stranded recovery
// calls OnBound when its teleport ended the wait. The stretch lives on the run owner's DcRunState (leftBehind), written
// only from the leader's tick (the members are on its map thread, as DcStrandedRecovery reads them). O(members) per
// tick, no path build but the leader's own step.
namespace DcLeftBehind
{
    enum class Move : uint8_t
    {
        None,    // nothing to walk: the advance stops the leader as before
        Step,    // walk `stepTo` (a step back towards the member)
        Riding,  // the last step is under way: let it run
    };

    Move OnWait(Player* leader, AiObjectContext* context, DcPartyState::SpreadGate const& gate, Position& stepTo);

    // The party gate passed: a stretch the rule acted in ends with its row.
    void OnReady(Player* leader);

    // The recovery teleported a member: the run owner's `left behind bound` row when the leader's wait was on a member
    // idle outside the gate (an open stretch with its idle clock armed); the stretch dropped either way.
    void OnBound(Player* owner, PlayerbotAI* ownerAI, uint32_t waitedS);
}

#endif  // _PLAYERBOT_DCLEFTBEHIND_H
