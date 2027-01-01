/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcNoFight.h"

#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/DcPullContext.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcEngageGeometry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcNoFightRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTargeting.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearTuning.h"

#include "AiObjectContext.h"
#include "CombatManager.h"
#include "CombatTarget.h"
#include "Creature.h"
#include "EventLog.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Pet.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "ThreatManager.h"
#include "Timer.h"

#include <algorithm>
#include <limits>
#include <vector>

namespace
{
    using DcNoFightRules::Memory;
    using DcNoFightRules::Route;
    using DcNoFightRules::Seen;

    // The live run's state on its owner; null when no unpaused run is on the member's map.
    DcRunState* RunOf(Player* bot)
    {
        Player* const owner = bot ? DcLeaderSignal::FindRunOwner(bot) : nullptr;
        PlayerbotAI* const ai = owner && owner->FindMap() == bot->FindMap() ? GET_PLAYERBOT_AI(owner) : nullptr;
        if (!ai)
            return nullptr;
        DcRunState& run = DcRun::Of(ai);
        return run.enabled && !run.paused ? &run : nullptr;
    }

    // The living members on the bot's map, the bot among them.
    template <typename Do>
    void EachMember(Player* bot, Do&& act)
    {
        act(bot);
        if (Group* const group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* const member = ref->GetSource(); member && member != bot && member->IsInWorld() &&
                                                             member->IsAlive() && member->FindMap() == bot->FindMap())
                    act(member);
    }

    Route RouteTo(Player* bot, Creature* creature)
    {
        std::vector<Player*> members;
        std::vector<float> yards;
        EachMember(bot, [&](Player* member)
        {
            members.push_back(member);
            yards.push_back(member->GetExactDist(creature));
        });
        return DcNoFightRules::AskNearest(yards, [&](std::size_t i)
        {
            return DcEngageGeometry::ReachForFight(members[i], creature, nullptr, nullptr, /*asApproach*/ true) !=
                   DcStuckCombatRules::Reach::None;
        });
    }

    // What the game says of the creature that needs no look over time. Raids keep their rules: nothing is hidden there.
    Seen SeenOf(Player* bot, Creature* creature)
    {
        PlayerbotAI* const ai = GET_PLAYERBOT_AI(bot);
        Seen seen;
        seen.boss = creature->IsDungeonBoss() || creature->isWorldBoss() ||
                    DcTargeting::IsDungeonBossEntry(ai->GetAiObjectContext(), creature->GetEntry()) ||
                    DcTargeting::IsBossSummon(creature);
        seen.inCombat = creature->IsInCombat();
        if (!bot->GetMap()->IsRaid())
        {
            seen.invisible = !creature->IsVisible();   // the script's switch, not stealth
            seen.immune = creature->IsImmuneToPC();
            seen.unselectable = creature->HasUnitFlag(UNIT_FLAG_NOT_SELECTABLE);
            seen.acts = creature->GetVictim() || creature->IsNonMeleeSpellCast(false);
        }
        return seen;
    }

    // Does a creature other than this one fight the party? One that lies too, or is no fight already, does not.
    bool OthersFight(Player* bot, Memory const& memory, Creature const* creature)
    {
        bool fight = false;
        EachMember(bot, [&](Player* member)
        {
            for (auto const& [guid, ref] : member->GetCombatManager().GetPvECombatRefs())
            {
                Unit* const other = ref ? ref->GetOther(member) : nullptr;
                Creature* const second = other ? other->ToCreature() : nullptr;
                if (second && second != creature && second->IsAlive() && !second->IsControlledByPlayer() &&
                    (!second->HasUnitFlag(UNIT_FLAG_NOT_SELECTABLE) || second->isMoving() || second->GetVictim() ||
                     second->IsNonMeleeSpellCast(false)) &&
                    member->GetExactDistSq(second) <= DC_ENGAGEMENT_RADIUS * DC_ENGAGEMENT_RADIUS &&
                    !DcNoFightRules::IsNoFight(memory, second->GetGUID().GetRawValue()))
                    fight = true;
            }
        });
        return fight;
    }

    void Look(Player* bot, Memory& memory, Creature* creature, uint32 now)
    {
        uint64 const guid = creature->GetGUID().GetRawValue();
        Seen seen = SeenOf(bot, creature);
        seen.evading = creature->GetCombatManager().IsInEvadeMode();
        seen.moving = creature->isMoving();
        seen.goingHome = creature->GetCombatManager().GetEvadeState() == EVADE_STATE_HOME;
        seen.othersFight = seen.unselectable && !seen.acts && OthersFight(bot, memory, creature);
        bool const before = DcNoFightRules::IsNoFight(memory, guid);
        Route const route =
            DcNoFightRules::RouteDue(memory, guid, seen, now) ? RouteTo(bot, creature) : Route::NotAsked;
        bool const after = DcNoFightRules::Note(memory, guid, seen, route, now);
        if (after != before)
        {
            DcNoFightRules::Mark const* const mark = DcNoFightRules::Find(memory, guid);
            char const* const why = DcNoFightRules::Hidden(seen) ? "it is hidden"
                                    : mark && mark->lyingSinceMs ? "it lies and only holds"
                                                                 : "nobody has a route to it";
            LOG_INFO("playerbots.dungeonclear",
                     "[DC:{}] {} (entry {}, spawn {}) at {:.1f}yd: {}{}{} (evading {}, moving {}, route {})",
                     bot->GetName(), creature->GetName(), creature->GetEntry(), creature->GetSpawnId(),
                     bot->GetExactDist(creature), after ? "no fight, " : "an ordinary fight again", after ? why : "",
                     after ? "; the party leaves it alone" : "", seen.evading, seen.moving,
                     route == Route::NotAsked ? "not asked" : (route == Route::Some ? "some" : "none"));
        }
    }

    // The driver's own holds on the creature: a target it kept for the pull, a pull under way, the scout's drag-back.
    void LeaderLetsGo(AiObjectContext* ctx, ObjectGuid guid)
    {
        DcPullContext& pull = ctx->GetValue<DcPullContext&>(DcKey::PullContext)->Get();
        if (pull.phase != DcPullPhase::Idle && (pull.pullTarget == guid || pull.tagTarget == guid))
            pull.Reset();
        if (pull.decisionTarget == guid)
            pull.decisionTarget = ObjectGuid::Empty;
        ObjectGuid const trash = ctx->GetValue<ObjectGuid>(DcKey::EngageTrashTarget)->Get();
        if (trash == guid)
            ctx->GetValue<ObjectGuid>(DcKey::EngageTrashTarget)->Set(ObjectGuid::Empty);
    }

    // Yards from a place to the nearest remembered creature.
    float YardsToNearest(std::vector<Creature*> const& creatures, Position const& place)
    {
        float nearest = std::numeric_limits<float>::max();
        for (Creature* const creature : creatures)
            nearest = std::min(nearest, creature->GetExactDist(&place));
        return nearest;
    }
}

void DcNoFight::Tick(Player* bot)
{
    PlayerbotAI* const ai = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
    if (!ai || !bot->IsInWorld() || !bot->IsAlive() || !bot->GetMap()->IsDungeon())
        return;
    AiObjectContext* const ctx = ai->GetAiObjectContext();
    uint32 const now = getMSTime();
    uint32& tickMs = DcRun::Own(ctx).noFightTickMs;
    if (tickMs && getMSTimeDiff(tickMs, now) < DcNoFightRules::kTickMs)
        return;
    tickMs = now ? now : 1;

    DcRunState* const run = RunOf(bot);
    if (!run || (!bot->IsInCombat() && !run->noFight))
        return;
    if (!run->noFight)
        run->noFight = std::make_shared<Memory>();
    Memory& memory = *run->noFight;

    // What holds the member, then what the run remembers: a creature it left behind is looked at too, so that it is an
    // ordinary creature again once it moves.
    std::vector<Creature*> creatures;
    for (auto const& [guid, ref] : bot->GetCombatManager().GetPvECombatRefs())
    {
        Unit* const other = ref ? ref->GetOther(bot) : nullptr;
        Creature* const creature = other ? other->ToCreature() : nullptr;
        if (creature && creature->IsAlive() && !creature->IsControlledByPlayer() &&
            bot->GetExactDistSq(creature) <= DC_ENGAGEMENT_RADIUS * DC_ENGAGEMENT_RADIUS)
            creatures.push_back(creature);
    }
    std::erase_if(memory.marks,
                  [&](DcNoFightRules::Mark const& mark)
                  {
                      Creature* const creature = ObjectAccessor::GetCreature(*bot, ObjectGuid(mark.guid));
                      if (!creature || !creature->IsAlive())
                          return true;
                      if (std::find(creatures.begin(), creatures.end(), creature) == creatures.end())
                          creatures.push_back(creature);
                      return false;
                  });

    bool const leads = DcLeaderSignal::IsDungeonClearLeader(bot);
    for (Creature* const creature : creatures)
    {
        Look(bot, memory, creature, now);
        if (!DcNoFightRules::IsNoFight(memory, creature->GetGUID().GetRawValue()))
        {
            if (Is(bot, creature))
                CombatTarget::EndLeaveAlone(ai, creature);
            continue;
        }
        CombatTarget::LeaveAlone(ai, creature, DcNoFightRules::kLeaveMs);
        if (Pet* const pet = bot->GetPet(); pet && pet->GetVictim() == creature)
            ai->PetFollow();
        if (leads)
            LeaderLetsGo(ctx, creature->GetGUID());
    }
    // The scout's hold waits for a drag-back; there is none under such a flag alone.
    if (leads && HeldOnly(bot))
        ctx->GetValue<DcPullContext&>(DcKey::PullContext)->Get().scoutAggroMs = 0;
}

bool DcNoFight::Hidden(Player* bot, Unit* unit)
{
    Creature* const creature = unit ? unit->ToCreature() : nullptr;
    return creature && GET_PLAYERBOT_AI(bot) && DcNoFightRules::Hidden(SeenOf(bot, creature));
}

bool DcNoFight::Is(Player* member, Unit const* unit)
{
    PlayerbotAI* const ai = member && unit ? GET_PLAYERBOT_AI(member) : nullptr;
    return ai && CombatTarget::Marked(ai, unit);
}

bool DcNoFight::HeldOnly(Player* member)
{
    PlayerbotAI* const ai = member && member->IsInCombat() ? GET_PLAYERBOT_AI(member) : nullptr;
    if (!ai || ai->EngineDropMarks().Empty())
        return false;
    bool held = false;
    for (auto const& [guid, ref] : member->GetCombatManager().GetPvECombatRefs())
    {
        Unit* const other = ref ? ref->GetOther(member) : nullptr;
        if (!other || !other->IsAlive() || other->FindMap() != member->FindMap() ||
            member->GetExactDistSq(other) > DC_ENGAGEMENT_RADIUS * DC_ENGAGEMENT_RADIUS)
            continue;
        if (!Is(member, other))
            return false;
        held = true;
    }
    return held;
}

bool DcNoFight::RestCanBeMet(Player* bot)
{
    DcRunState* const run = RunOf(bot);
    if (!run || !run->noFight || run->noFight->wait.over)
        return false;
    bool any = false;
    bool all = true;
    EachMember(bot, [&](Player* member)
    {
        if (!member->IsInCombat())
            return;
        any = true;
        all = all && HeldOnly(member);
    });
    return any && all;
}

bool DcNoFight::StepBack(Player* leader, Position& stepTo, bool& riding)
{
    riding = false;
    DcRunState* const run = RunOf(leader);
    if (!run || !run->noFight)
        return false;
    Memory& memory = *run->noFight;
    Player* held = nullptr;
    EachMember(leader, [&](Player* member)
    {
        if (!held && HeldOnly(member))
            held = member;
    });
    uint32 const now = getMSTime();
    if (DcNoFightRules::WaitStep(memory.wait, now, held != nullptr))
    {
        // The bound: the party goes on as it is, and the night sees where.
        PlayerbotAI* const ai = GET_PLAYERBOT_AI(leader);
        Map* const map = leader->GetMap();
        LOG_INFO("playerbots.dungeonclear",
                 "[DC:{}] no fight: the party waited {}s for rest while {} was held; it goes on as it is",
                 leader->GetName(), DcNoFightRules::kWaitBoundMs / IN_MILLISECONDS, held->GetName());
        EventLog::DungeonRun(leader, run->runMap ? run->runMap : map->GetId(),
                             DcRunRowRules::StuckWord(DcRunRowRules::Stuck::Held), DcActionShared::RunPoint(ai, map));
    }
    if (!held || memory.wait.over)
        return false;
    if (memory.stepMs && leader->isMoving() && getMSTimeDiff(memory.stepMs, now) < DcNoFightRules::kWaitGapMs)
    {
        riding = true;
        return true;
    }

    std::vector<Creature*> creatures;
    for (DcNoFightRules::Mark const& mark : memory.marks)
        if (mark.noFight)
            if (Creature* const creature = ObjectAccessor::GetCreature(*leader, ObjectGuid(mark.guid)))
                creatures.push_back(creature);
    std::vector<Position> const& way =
        GET_PLAYERBOT_AI(leader)
            ->GetAiObjectContext()
            ->GetValue<DcPullContext&>(DcKey::PullContext)
            ->Get()
            .breadcrumbs;
    std::vector<float> distances;
    distances.reserve(way.size());
    for (Position const& place : way)
        distances.push_back(YardsToNearest(creatures, place));
    float const here = YardsToNearest(creatures, leader->GetPosition());
    std::size_t const spot = DcNoFightRules::RestSpot(distances, here);
    if (spot == DcNoFightRules::kNoSpot)
        return false;
    stepTo = way[spot];
    memory.stepMs = now ? now : 1;
    LOG_INFO("playerbots.dungeonclear",
             "[DC:{}] no fight: back {:.0f}yd to rest, {:.0f}yd from the creature that holds {} (here {:.0f}yd)",
             leader->GetName(), leader->GetExactDist(&stepTo), distances[spot], held->GetName(), here);
    return true;
}

void DcNoFight::LetGo(Player* bot)
{
    std::vector<ObjectGuid> holders;
    for (auto const& [guid, ref] : bot->GetCombatManager().GetPvECombatRefs())
        if (ref && Is(bot, ref->GetOther(bot)))
            holders.push_back(ref->GetOther(bot)->GetGUID());
    if (holders.empty())
        return;
    std::vector<Unit*> side;
    EachMember(bot, [&](Player* member)
    {
        side.push_back(member);
        for (Unit* const own : member->m_Controlled)
            if (own && own->IsInWorld())
                side.push_back(own);
    });
    for (ObjectGuid const guid : holders)
        for (Unit* const unit : side)
        {
            // Asked anew each time: the last reference that ends sends the creature home, and it ends the rest itself.
            Creature* const creature = ObjectAccessor::GetCreature(*bot, guid);
            if (!creature)
                break;
            creature->GetThreatMgr().ClearThreat(unit);
            auto const& refs = unit->GetCombatManager().GetPvECombatRefs();
            if (auto const it = refs.find(guid); it != refs.end())
                it->second->EndCombat();
        }
}
