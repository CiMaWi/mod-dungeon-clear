/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcHandIn.h"

#include <atomic>
#include <cmath>
#include <utility>
#include <vector>

#include "DungeonQuests.h"
#include "Log.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "Timer.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Settings/DcSettings.h"

namespace
{
// Every point of every run gets its own id, so a member's plan of an earlier run never passes for this one's
std::atomic<uint32> _nextPoint{1};

DcHandInRules::State& StateOf(AiObjectContext* context)
{
    return context->GetValue<DcHandInRules::State&>(DcKey::HandIn)->Get();
}
}  // namespace

namespace DcHandIn
{
void BeginPoint(Player* owner, AiObjectContext* context)
{
    if (!owner || !context)
        return;
    DcHandInRules::Point& point = StateOf(context).point;
    point.id = _nextPoint.fetch_add(1);
    point.x = owner->GetPositionX();
    point.y = owner->GetPositionY();
    point.z = owner->GetPositionZ();
}

DcHandInRules::Plan& Refresh(Player* bot, AiObjectContext* context, Player* owner)
{
    DcHandInRules::Plan& plan = StateOf(context).plan;
    PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
    if (!ownerAI || owner->GetMapId() != bot->GetMapId())
        return plan;
    DcHandInRules::Point const point = StateOf(ownerAI->GetAiObjectContext()).point;
    if (!point.id || plan.point == point.id)
        return plan;

    std::vector<DcHandInRules::Candidate> list;
    for (DungeonQuests::InsideEnder const& ender : DungeonQuests::EndersInside(bot))
    {
        DcHandInRules::Candidate candidate;
        candidate.quest = ender.quest;
        candidate.ender = ender.ender.GetRawValue();
        float const dx = ender.x - point.x;
        float const dy = ender.y - point.y;
        float const dz = ender.z - point.z;
        candidate.yards = std::sqrt(dx * dx + dy * dy + dz * dz);
        candidate.alive = ender.alive;
        list.push_back(candidate);
        LOG_DEBUG("playerbots.dungeonclear", "[DC:{}] hand-in: quest {} ender {} at {:.1f}yd from the point{}",
                  bot->GetName(), ender.quest, ender.ender.ToString(), candidate.yards,
                  ender.alive ? "" : " (dead)");
    }
    DcHandInRules::Begin(plan, point.id, std::move(list));
    return plan;
}

float BoundYards(Player* bot)
{
    return DcSettings::GetFloat(bot, "HandInBoundYards");
}

uint32 WaitMs(Player* bot)
{
    return DcSettings::GetUInt(bot, "HandInWaitSeconds") * IN_MILLISECONDS;
}

bool Waiting(Player* member)
{
    PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
    if (!memberAI)
        return false;
    return DcHandInRules::Waiting(StateOf(memberAI->GetAiObjectContext()).plan, getMSTime(), WaitMs(member));
}
}  // namespace DcHandIn
