/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcRunProgress.h"

#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/DcRunState.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRecord.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTargeting.h"

#include <optional>
#include <unordered_set>

#include "AiObjectContext.h"
#include "Creature.h"
#include "Group.h"
#include "InstanceScript.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "TestConstraints.h"
#include "Timer.h"

namespace
{
    // Progress epsilon (yards): the tank must close on the next anchor by at least
    // this much versus its closest-ever approach to count as progress. Matches the
    // harness livelock net so the two agree on what "closing distance" means.
    constexpr float DC_PROGRESS_EPSILON_YD = 1.0f;
}

namespace DcRunProgress
{
    bool Detect(Player* leader, PlayerbotAI* leaderAI, Mark& mark)
    {
        if (!leader || !leaderAI)
            return false;

        AiObjectContext* ctx = leaderAI->GetAiObjectContext();
        if (!ctx)
            return false;

        bool progressed = false;

        uint32 encounterMask = mark.mask;
        if (InstanceScript* inst = DcTargeting::GetInstanceScript(leader))
            encounterMask = inst->GetCompletedEncounterMask();
        if (encounterMask != mark.mask)
        {
            mark.mask = encounterMask;
            progressed = true;
        }

        std::size_t const anchors =
            ctx->GetValue<std::unordered_set<uint32>&>(DcKey::ClearedAnchors)->Get().size();
        if (static_cast<uint32>(anchors) != mark.anchors)
        {
            mark.anchors = static_cast<uint32>(anchors);
            progressed = true;
        }

        std::optional<DungeonBossInfo> const next =
            ctx->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Get();
        if (next.has_value() && next->mapId == leader->GetMapId())
        {
            // Re-arm on target change: distance to a NEW anchor is unrelated to the
            // best held for the old one, and would otherwise read as an instant
            // regression that never recovers.
            if (next->entry != mark.bossEntry)
            {
                mark.bossEntry = next->entry;
                mark.bestDist = -1.0f;
            }
            float const dist = leader->GetDistance(next->x, next->y, next->z);
            if (mark.bestDist < 0.0f || dist < mark.bestDist - DC_PROGRESS_EPSILON_YD)
            {
                mark.bestDist = dist;
                progressed = true;
            }
        }

        return progressed;
    }

    void Stamp(Mark& mark, std::uint32_t nowMs)
    {
        mark.stampMs = nowMs ? nowMs : 1;
    }

    bool Stale(Mark const& mark, std::uint32_t nowMs, std::uint32_t windowMs)
    {
        if (mark.stampMs == 0 || windowMs == 0)
            return false;
        // Unsigned wraparound is correct here: both stamps come off the same
        // monotonic getMSTime() clock, so the difference stays right across the
        // 32-bit rollover.
        return (nowMs - mark.stampMs) >= windowMs;
    }
}

namespace DcStillClock
{
    void Look(Player* bot, AiObjectContext* context)
    {
        if (!bot || !context || !bot->IsInWorld())
            return;
        DcRunState& run = DcRun::Of(context);
        uint32 const now = getMSTime();
        if (!run.enabled || !DcStillRules::Due(run.still, now) || !DcLeaderSignal::IsDungeonClearLeader(bot))
            return;

        DcStillRules::Facts facts;
        if (InstanceScript* inst = DcTargeting::GetInstanceScript(bot))
            facts.mask = inst->GetCompletedEncounterMask();
        facts.anchors = static_cast<uint32>(
            context->GetValue<std::unordered_set<uint32>&>(DcKey::ClearedAnchors)->Get().size());
        std::optional<DungeonBossInfo> const next =
            context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Get();
        if (next.has_value() && next->mapId == bot->GetMapId())
        {
            facts.bossEntry = next->entry;
            facts.bossDist = bot->GetDistance(next->x, next->y, next->z);
        }
        facts.leader = bot->GetGUID().GetRawValue();

        auto const see = [&](Player* member)
        {
            if (member && member->IsInWorld() && member->IsAlive() && member->FindMap() == bot->FindMap())
                facts.members.push_back(
                    {member->GetGUID().GetRawValue(),
                     {member->GetPositionX(), member->GetPositionY(), member->GetPositionZ()}});
        };
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                see(ref->GetSource());
        }
        else
            see(bot);

        DcStillRules::Look(run.still, facts, now);
    }

    std::uint32_t BoundMs(PlayerbotAI* botAI)
    {
        return TestConstraints::GiveUpShortened(botAI->testConstraints) ? DcStillRules::kTestBoundMs
                                                                        : DcStillRules::kBoundMs;
    }

    bool Over(Player* bot, PlayerbotAI* botAI)
    {
        if (!bot || !botAI || !bot->IsInWorld() || !bot->IsAlive() || !bot->GetMap()->IsDungeon())
            return false;
        DcRunState const& run = DcRun::Of(botAI);
        return run.enabled && DcStillRules::Over(run.still, getMSTime(), BoundMs(botAI)) &&
               DcLeaderSignal::IsDungeonClearLeader(bot);
    }

    void Killed(Unit* victim, Unit* killer)
    {
        if (!victim || !killer || !victim->IsCreature() || !victim->FindMap() || !victim->FindMap()->IsDungeon())
            return;
        // A member's pet or totem is no creature the party fought
        if (victim->GetCharmerOrOwnerPlayerOrPlayerItself())
            return;
        Player* const member = killer->GetCharmerOrOwnerPlayerOrPlayerItself();
        if (!member || member->FindMap() != victim->FindMap())
            return;
        if (DcRunState* const run = DcRecord::RunHere(member))
        {
            Creature* const creature = victim->ToCreature();
            DcStillRules::Killed(run->still, creature->GetSpawnId(), creature->GetEntry(), getMSTime());
        }
    }

    void NoteEventStep(Player* bot, std::uint32_t eventId, std::uint32_t step, bool advanced)
    {
        DcRunState* const run = bot ? DcRecord::RunHere(bot) : nullptr;
        if (!run)
            return;
        DcStillRules::Stage(run->still, eventId, step);
        if (advanced)
            DcStillRules::Reached(run->still, eventId, step, getMSTime());
    }
}
