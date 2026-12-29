/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCOWNFIGHT_H
#define _PLAYERBOT_DCOWNFIGHT_H

#include "ObjectGuid.h"

class PlayerbotAI;

// A member of a dungeon run opens no fight of its own (dungeons WD23-ii; the rule: Util/DcOwnFightRules.h). Read by
// the non-combat multiplier for the bot's own pickers and by mod-playerbots' quest attack door
// (NewRpgAttackQuestTargetAction::refusesOwnFight), which its executors and the walk's attack call directly.
namespace DcOwnFight
{
    // The bot's own fights are refused now. O(1) outside a dungeon or raid instance; inside, reads the bot's run
    // state and resolves its run's owner on the same map (the same thread).
    bool Refuses(PlayerbotAI* botAI);

    // Adds the group's marked creatures that the bot's target picks leave out (DcOwnFightRules::LeavesMarkOut). Reads
    // the group's eight marks; asks Refuses only when one of them is to be left out.
    void LeaveOutIdleMarks(PlayerbotAI* botAI, GuidSet& exclusions);
}

#endif
