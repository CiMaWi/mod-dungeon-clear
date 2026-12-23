/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCBOSSKNOWLEDGEBOT_H
#define _PLAYERBOT_DCBOSSKNOWLEDGEBOT_H

#include "DcBossKnowledge.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Script/Playerbots.h"

namespace DcBossKnowledge
{
    // Asked of the bot's copy of the book; a player without a bot AI knows no fight.
    inline bool Applies(Player* bot, Registry registry, uint32 mapId, uint32 entry)
    {
        uint32 const encounter = EncounterFor(registry, mapId, entry);
        if (encounter == WAY_THROUGH)
            return true;

        PlayerbotAI* botAI = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
        return botAI && botAI->GetEncounterKnowledge().Knows(encounter);
    }
}

#endif  // _PLAYERBOT_DCBOSSKNOWLEDGEBOT_H
