/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "Ai/Dungeon/DungeonClear/Util/DcWayPull.h"

#include <algorithm>
#include <optional>
#include <unordered_set>
#include <vector>

#include "AttackersValue.h"
#include "Creature.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Playerbots.h"
#include "TemporarySummon.h"
#include "World.h"

#include "Ai/Dungeon/DungeonClear/Data/BossPullbackRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/DcNeverTargetRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTargeting.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWayPullRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.h"
#include "Util/DcWalkGoalCompat.h"

namespace
{
    using DcWayPullRules::Act;

    char const* WordOf(Act act)
    {
        switch (act)
        {
            case Act::None: return "gone, the way is clear";
            case Act::FightWithNext: return "fought with the next boss";
            case Act::LeaveToPullBack: return "left to the next boss's pull-back";
            case Act::NextBoss: return "a boss, now the next one";
            case Act::Pull: return "the next pull";
            case Act::WalkOn: return "walking on";
        }
        return "";
    }

    bool EventRuns(AiObjectContext* context, uint32 mapId)
    {
        for (char const* key : {DcKey::EventProgress, DcKey::ConditionalEventProgress})
            if (DungeonEventExecutor::IsProgressFresh(
                    context->GetValue<DungeonEventProgress&>(key)->Get(), mapId))
                return true;
        return false;
    }

    DcWayPullRules::Blocker Read(Player* bot, AiObjectContext* context, Unit* unit, Creature const* nextBoss)
    {
        DcWayPullRules::Blocker b;
        b.alive = unit && unit->IsAlive();
        if (!b.alive)
            return b;
        b.bossSummon = DcTargeting::IsBossSummon(unit);
        uint32 entry = unit->GetEntry();
        if (b.bossSummon)
            if (Unit const* summoner = unit->ToCreature()->ToTempSummon()->GetSummonerUnit())
                entry = summoner->GetEntry();
        for (DungeonBossInfo const& info :
             context->GetValue<std::vector<DungeonBossInfo>>(DcKey::DungeonBosses)->Get())
        {
            if (info.entry != entry)
                continue;
            b.bossEntry = entry;
            b.bossOpen = info.kind == DungeonAnchorKind::Boss && !info.skipByDesign &&
                         !context->GetValue<std::unordered_set<uint32>&>(DcKey::Skipped)->Get().count(entry) &&
                         !context->GetValue<std::unordered_set<uint32>&>(DcKey::ClearedAnchors)->Get().count(entry);
            break;
        }
        if (nextBoss)
            b.toNextBossYd = unit->GetExactDist(nextBoss);
        b.attackable = AttackersValue::IsPossibleTarget(unit, bot) &&
                       !DcNeverTargetRegistry::IsNeverTarget(bot->GetMapId(), unit->GetEntry(),
                                                             unit->GetPositionX(), unit->GetPositionY());
        return b;
    }

    void Take(PlayerbotAI* botAI, AiObjectContext* context, std::vector<ObjectGuid> const& by)
    {
        Player* bot = botAI->GetBot();
        DcRunState& run = DcRun::Of(context);
        Value<std::optional<DungeonBossInfo>>* const nextValue =
            context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss);
        std::optional<DungeonBossInfo> const next = nextValue->Get();
        if (!next.has_value())
            return;
        Creature const* const nextBoss =
            next->kind == DungeonAnchorKind::Boss ? DcTargeting::GetLiveBoss(bot, context, next->entry) : nullptr;

        DcWayPullRules::Run facts;
        facts.nextEntry = next->entry;
        // Never walked to, so neither he nor what stands with him is named (the advance rung leaves him out the same
        // way); any other creature on the way to his camp is a pull as elsewhere
        facts.nextPulledBack = BossPullbackRegistry::Find(bot->GetMapId(), next->entry) != nullptr;
        facts.choiceTaken = run.selectedBossEntry != 0 || EventRuns(context, bot->GetMapId());
        facts.togetherYd = sWorld->getFloatConfig(CONFIG_CREATURE_FAMILY_ASSISTANCE_RADIUS);
        for (ObjectGuid const& guid : by)
        {
            Unit* const unit = ObjectAccessor::GetUnit(*bot, guid);
            DcWayPullRules::Blocker const blocker = Read(bot, context, unit, nextBoss);
            Act const act = DcWayPullRules::Decide(blocker, facts);
            LOG_INFO("playerbots.dungeonclear",
                     "[DC:{}] way blocked by {} ({:.1f}yd, {:.1f}yd from the next boss {}): {}",
                     bot->GetName(), guid.ToString(), unit ? bot->GetExactDist(unit) : -1.0f, blocker.toNextBossYd,
                     next->entry, WordOf(act));
            if (act == Act::None || act == Act::LeaveToPullBack)
                continue;
            DcWayPullRules::Keep(run.wayPulls, guid.GetRawValue(), act == Act::Pull);
            if (act != Act::NextBoss)
                continue;
            // The same override as `dc go`'s: his death or an authoritative completion ends it. The next tick reads
            // him, and the driver's boss change resets the approach
            run.selectedBossEntry = blocker.bossEntry;
            run.wayBossEntry = blocker.bossEntry;
            facts.choiceTaken = true;
            nextValue->Reset();
        }
        context->GetValue<ObjectGuid>(DcKey::PullTarget)->Reset();
    }
}  // namespace

void DcWayPull::Step(PlayerbotAI* botAI, AiObjectContext* context)
{
    if (!botAI || !context)
        return;
    std::vector<ObjectGuid> by;
    if (DcWalkGoal::TakeBlocked(botAI, by))
        Take(botAI, context, by);

    std::vector<DcWayPullRules::Held>& held = DcRun::Of(context).wayPulls;
    if (held.empty())
        return;
    Player* bot = botAI->GetBot();
    held.erase(std::remove_if(held.begin(), held.end(),
                              [bot](DcWayPullRules::Held const& h)
                              {
                                  Unit const* unit = ObjectAccessor::GetUnit(*bot, ObjectGuid(h.guid));
                                  return !unit || !unit->IsAlive();
                              }),
               held.end());
    for (DcWayPullRules::Held const& h : held)
        DcWalkGoal::NoteBeside(botAI, ObjectGuid(h.guid));
}
