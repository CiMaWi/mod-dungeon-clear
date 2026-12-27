/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DungeonClearActions.h"

#include <algorithm>
#include <vector>

#include "Creature.h"
#include "EventLog.h"
#include "GameObject.h"
#include "Log.h"
#include "NewRpgBaseAction.h"
#include "ObjectAccessor.h"
#include "ObjectDefines.h"
#include "Player.h"
#include "Playerbots.h"
#include "Timer.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcHandIn.h"
#include "Ai/Dungeon/DungeonClear/Util/DcMovement.h"

namespace
{
// Within the game's quest-giver reach (INTERACTION_DISTANCE, measured between the bodies' edges) with a margin
constexpr float HAND_IN_REACH = INTERACTION_DISTANCE - 1.0f;

bool Ready(Player* bot, WorldObject* ender, uint32 quest)
{
    if (!ender || ender->GetMapId() != bot->GetMapId() || bot->GetQuestStatus(quest) != QUEST_STATUS_COMPLETE)
        return false;
    if (Creature* creature = ender->ToCreature())
        return creature->IsAlive();
    if (GameObject* object = ender->ToGameObject())
        return object->isSpawned();
    return false;
}
}  // namespace

bool DungeonClearHandInAction::Execute(Event /*event*/)
{
    Player* owner = AI_VALUE(Player*, DcKey::PartyTank);
    if (!owner)
        return false;
    DcHandInRules::Plan& plan = DcHandIn::Refresh(bot, context, owner);
    uint32 const now = getMSTime();
    uint32 const waitMs = DcHandIn::WaitMs(bot);
    uint32 const quest = DcHandInRules::Next(plan, DcHandIn::BoundYards(bot), now, waitMs);
    if (!quest)
        return false;

    ObjectGuid const guid(plan.ender);
    WorldObject* ender = ObjectAccessor::GetWorldObject(*bot, guid);
    bool const ready = Ready(bot, ender, quest);
    float const yards = ready ? bot->GetDistance(ender) : 0.0f;
    switch (DcHandInRules::Decide(ready, DcHandInRules::WindowOpen(plan, now, waitMs), yards, HAND_IN_REACH))
    {
        case DcHandInRules::Act::GiveUp:
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] hand-in: quest {} given up after {}s ({})", bot->GetName(),
                     quest, DcHandInRules::Seconds(plan.pickMs, now), ready ? "the wait ran out" : "ender not ready");
            DcHandInRules::End(plan, quest);
            return false;

        case DcHandInRules::Act::Walk:
            // As the rez walk (DungeonClearRezPartyAction): a stale wait of a cancelled leg is dropped, the move goes
            // at combat priority so follow-tank's and hold-at-camp's moves cannot refuse it, and the tick is owned
            // whatever DcMoveTo returned (false is a duplicate of the glide already running)
            if (!bot->isMoving())
                DcMovement::ClearMovementWait(bot);
            DcMoveTo(ender->GetMapId(), ender->GetPositionX(), ender->GetPositionY(), ender->GetPositionZ(),
                     /*idle*/ false, /*react*/ false, /*normal_only*/ false, /*exact_waypoint*/ false,
                     MovementPriority::MOVEMENT_COMBAT);
            return true;

        case DcHandInRules::Act::HandIn:
            break;
    }

    DcMovement::StopBot(bot, DcMovement::Stop::Soft);
    std::vector<uint32> complete;
    for (DcHandInRules::Candidate const& candidate : plan.list)
        if (bot->GetQuestStatus(candidate.quest) == QUEST_STATUS_COMPLETE &&
            std::find(complete.begin(), complete.end(), candidate.quest) == complete.end())
            complete.push_back(candidate.quest);
    NewRpgBaseAction::HandInAt(botAI, guid);
    // The giver visit's turn-in hands in every quest complete at this ender: each one of the list it handed in gets
    // its row and leaves it; the picked one leaves it in any case (a refusal is not tried again). Handed in: complete
    // before, and now gone from the log (a repeatable one) or rewarded. One a reward took the items of is incomplete
    uint32 const seconds = DcHandInRules::Seconds(plan.pickMs, now);
    bool picked = false;
    for (uint32 const done : complete)
    {
        QuestStatus const status = bot->GetQuestStatus(done);
        if (status != QUEST_STATUS_NONE && status != QUEST_STATUS_REWARDED)
            continue;
        picked = picked || done == quest;
        EventLog::DungeonRun(bot, bot->GetMapId(), DcHandInRules::ROW_WORD, done, seconds);
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] hand-in: quest {} handed in at {} after {}s", bot->GetName(),
                 done, guid.ToString(), seconds);
        DcHandInRules::End(plan, done);
    }
    if (!picked)
    {
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] hand-in: quest {} refused at {} after {}s", bot->GetName(), quest,
                 guid.ToString(), seconds);
        DcHandInRules::End(plan, quest);
    }
    return true;
}
