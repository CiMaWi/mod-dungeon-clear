/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCHOLDTRACE_H
#define _PLAYERBOT_DCHOLDTRACE_H

#include <string>

class Player;
class Unit;

// What holds the leader and what holds each member in combat (dungeons WF1a, DcHoldTraceRules): INFO, on a change only.
// It reads the gates and moves none of their latches.
namespace DcHoldTrace
{
    // The run's leader, once per tick from a rung both his engines run.
    void Note(Player* leader);

    // The first contact line's part about who began it: the member's own act (its target, its last spell, its pet) or
    // the creature.
    std::string ActWord(Player* member, Unit* enemy);
}

#endif  // _PLAYERBOT_DCHOLDTRACE_H
