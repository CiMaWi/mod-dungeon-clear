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
#include "Ai/Dungeon/DungeonClear/DcApproachState.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/ChunkedPathfinder.h"
#include "Ai/Dungeon/DungeonClear/Util/DcEngageGeometry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTargeting.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWayPullRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearTuning.h"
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
        {
            b.toNextBossYd = unit->GetExactDist(nextBoss);
            b.besideNext = DcEngageGeometry::FightsBeside(unit->ToCreature(), nextBoss);
        }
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
        facts.nextPulledBack = BossPullbackRegistry::Find(bot, bot->GetMapId(), next->entry) != nullptr;
        facts.choiceTaken = run.selectedBossEntry != 0 || EventRuns(context, bot->GetMapId());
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

    DcApproachState& ApproachOf(AiObjectContext* context)
    {
        return context->GetValue<DcApproachState&>(DcKey::ApproachState)->Get();
    }

    // Where the route leads: the next boss, alive where he stands, else his place
    std::optional<Position> RouteGoal(Player* bot, AiObjectContext* context)
    {
        std::optional<DungeonBossInfo> const next =
            context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Get();
        if (!next.has_value())
            return std::nullopt;
        if (next->kind == DungeonAnchorKind::Boss && !BossPullbackRegistry::Find(bot->GetMapId(), next->entry))
            if (Creature const* const boss = DcTargeting::GetLiveBoss(bot, context, next->entry))
                return boss->GetPosition();
        return Position(next->x, next->y, next->z);
    }

    // For a walk that was given up without a creature named: the one the movement layer went round or stopped at, else
    // the nearest on the way there that is not set aside. The nearest alone does not do: the layer goes round a
    // creature beside the way too, so the same walk grew again and again
    void TakeOnWay(PlayerbotAI* botAI, AiObjectContext* context, ObjectGuid before,
                   std::optional<Position> const& goal)
    {
        Player* bot = botAI->GetBot();
        DcWalkHoldRules::Asides const& asides = ApproachOf(context).walkAsides;
        auto const aside = [&](ObjectGuid guid)
        { return asides.Has(guid.GetRawValue(), bot->GetPositionX(), bot->GetPositionY(), getMSTime()); };
        std::vector<ObjectGuid> by;
        Movement::PointsArray way;
        Unit const* const met = before ? ObjectAccessor::GetUnit(*bot, before) : nullptr;
        if (met && met->ToCreature() && met->IsAlive() && !aside(before))
            by.push_back(before);
        else if (goal && DcEngageGeometry::ComputeCorridor(bot, goal->GetPositionX(), goal->GetPositionY(),
                                                      goal->GetPositionZ(), way))
        {
            GuidVector candidates = context->GetValue<GuidVector>(DcKey::FarTargets)->Get();
            if (candidates.empty())
                candidates = context->GetValue<GuidVector>(DcKey::Stock::PossibleTargets)->Get();
            std::erase_if(candidates, aside);
            if (Unit const* const unit = DcTargeting::FindBlockingTrashCorridor(bot, way, DC_CORRIDOR_LOOKAHEAD,
                                                                                DC_CORRIDOR_WIDTH, candidates))
                by.push_back(unit->GetGUID());
        }
        Take(botAI, context, by);
    }
}  // namespace

bool DcWayPull::IsSetAside(Player* bot, AiObjectContext* context, ObjectGuid target)
{
    return ApproachOf(context).walkAsides.Has(target.GetRawValue(), bot->GetPositionX(), bot->GetPositionY(),
                                              getMSTime());
}

void DcWayPull::SetAside(PlayerbotAI* botAI, AiObjectContext* context, ObjectGuid target)
{
    Player* bot = botAI->GetBot();
    DcApproachState& appr = ApproachOf(context);
    appr.walkAsides.Add(target.GetRawValue(), bot->GetPositionX(), bot->GetPositionY(), getMSTime());
    appr.engageWalkWatchTarget.Clear();
    appr.engageWalkWatch = DungeonClearMath::WalkInWatch{};
    appr.engageWalkTarget.Clear();
    appr.engageWalkMs = 0;
    appr.walkHold = {};
    context->GetValue<ObjectGuid>(DcKey::EngageTrashTarget)->Set(ObjectGuid::Empty);
    DcWalkGoal::Drop(botAI);
}

Unit* DcWayPull::LedTarget(PlayerbotAI* botAI, AiObjectContext* context)
{
    Player* bot = botAI->GetBot();
    DcApproachState& appr = ApproachOf(context);
    uint32 const now = getMSTime();
    if (appr.engageWalkTarget.IsEmpty() || appr.engageWalkMs == 0 || bot->IsInCombat() ||
        getMSTimeDiff(appr.engageWalkMs, now) > DcWalkHoldRules::kGapMs || !DcWalkGoal::Leads(botAI))
        return nullptr;
    Unit* const target = ObjectAccessor::GetUnit(*bot, appr.engageWalkTarget);
    Creature const* const creature = target ? target->ToCreature() : nullptr;
    if (!target || !target->IsAlive() || !bot->IsHostileTo(target) || (creature && creature->IsInEvadeMode()))
    {
        appr.engageWalkTarget.Clear();
        appr.engageWalkMs = 0;
        DcWalkGoal::Drop(botAI);
        return nullptr;
    }
    appr.engageWalkMs = now ? now : 1;
    DcWalkGoal::Note(botAI, target->GetGUID());
    return target;
}

bool DcWayPull::EndGrownWalk(PlayerbotAI* botAI, AiObjectContext* context, Unit* target)
{
    Player* bot = botAI->GetBot();
    std::optional<DungeonBossInfo> const next =
        context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Get();
    std::optional<Position> const goal = target ? target->GetPosition() : RouteGoal(bot, context);
    if (!goal || !next)
        return false;
    uint64 const id = target ? target->GetGUID().GetRawValue() : next->entry;
    // Two memories: with one, a rung's look at its target and Advance's at the route in turn began the walk anew
    DcApproachState& appr = ApproachOf(context);
    DcWalkHoldRules::Walk& walk = target ? appr.walkHold : appr.routeHold;
    uint32 const now = getMSTime();
    if (!DcWalkHoldRules::Due(walk, id, now))
        return false;
    float const rest =
        ChunkedPathfinder::YardsTo(bot, goal->GetPositionX(), goal->GetPositionY(), goal->GetPositionZ());
    DcWalkHoldRules::Verdict const verdict = DcWalkHoldRules::Observe(
        walk, {id, bot->GetPositionX(), bot->GetPositionY(), rest, bot->GetExactDist(*goal), now});
    LOG_DEBUG("playerbots.dungeonclear",
              "[DC:{}] walk look: {} {:.1f}yd left, {:.1f}yd at its begin, {:.1f}yd walked, led {}, at "
              "({:.0f}, {:.0f})",
              bot->GetName(), target ? target->GetGUID().ToString() : next->name, rest, walk.beginYd, walk.walkedYd,
              DcWalkGoal::Leads(botAI), bot->GetPositionX(), bot->GetPositionY());
    // Only a walk the layer leads is ended here: the driver's own have their ladders
    if (verdict == DcWalkHoldRules::Verdict::Walk || !DcWalkGoal::Leads(botAI))
        return false;

    LOG_INFO("playerbots.dungeonclear",
             "[DC:{}] walk ended: the way to {} {}, {:.1f}yd left, {:.1f}yd at its begin, {:.1f}yd walked{}",
             bot->GetName(), target ? target->GetGUID().ToString() : next->name,
             verdict == DcWalkHoldRules::Verdict::Grows ? "grows" : "goes too far round", rest, walk.beginYd,
             walk.walkedYd, target ? ", set aside" : "");
    ObjectGuid const before = DcWalkGoal::Before(botAI);
    if (target)
        SetAside(botAI, context, target->GetGUID());
    else
    {
        walk = {};
        DcWalkGoal::Drop(botAI);
    }
    TakeOnWay(botAI, context, before, goal);
    return true;
}

void DcWayPull::Heard(PlayerbotAI* botAI)
{
    if (!botAI || !botAI->GetAiObjectContext())
        return;
    DcApproachState& appr = ApproachOf(botAI->GetAiObjectContext());
    if (appr.wayAskedMs && getMSTimeDiff(appr.wayAskedMs, getMSTime()) <= kDriverAsksMs)
        appr.wayLaunch = DcWalkGoal::Hear(botAI);
}

void DcWayPull::Step(PlayerbotAI* botAI, AiObjectContext* context)
{
    if (!botAI || !context)
        return;
    DcApproachState& asked = ApproachOf(context);
    asked.wayAskedMs = std::max<uint32>(getMSTime(), 1);
    std::vector<ObjectGuid> by;
    if (DcWalkGoal::WalkBlocked(botAI, asked.wayLaunch, by))
    {
        if (!by.empty())
            Take(botAI, context, by);
        else
        {
            // Creatures it could fight close the way together, and the layer names none of them: the walk-in's target
            // is set aside, and the one it stopped at is taken (dungeons WJ29b)
            Player* bot = botAI->GetBot();
            DcApproachState const& appr = ApproachOf(context);
            ObjectGuid const target =
                appr.engageWalkMs && getMSTimeDiff(appr.engageWalkMs, getMSTime()) <= DcWalkHoldRules::kGapMs
                    ? appr.engageWalkTarget
                    : ObjectGuid::Empty;
            Unit const* const unit = target ? ObjectAccessor::GetUnit(*bot, target) : nullptr;
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] way blocked by nobody named, walk to {}{}", bot->GetName(),
                     target ? target.ToString() : "the next boss", target ? ": set aside" : "");
            ObjectGuid const before = DcWalkGoal::Before(botAI);
            if (target)
                SetAside(botAI, context, target);
            TakeOnWay(botAI, context, before, unit ? unit->GetPosition() : RouteGoal(bot, context));
        }
    }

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
