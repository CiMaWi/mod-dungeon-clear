/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcHoldTrace.h"

#include "DcClock.h"
#include "Ai/Dungeon/DungeonClear/DcApproachState.h"
#include "Ai/Dungeon/DungeonClear/DcPullContext.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcCombatFlag.h"
#include "Ai/Dungeon/DungeonClear/Util/DcHoldTraceRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcNoFight.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPartyState.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSmartRest.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearTuning.h"

#include "AiObjectContext.h"
#include "CombatManager.h"
#include "Creature.h"
#include "Engine.h"
#include "GameTime.h"
#include "Group.h"
#include "LastSpellCastValue.h"
#include "Log.h"
#include "Pet.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "StringFormat.h"
#include "Timer.h"

namespace
{
    using DcHoldTraceRules::Gate;
    using DcHoldTraceRules::Held;

    std::string UnitWord(Unit* unit)
    {
        if (!unit)
            return "-";
        Creature* const creature = unit->ToCreature();
        return creature && creature->GetSpawnId()
                   ? Acore::StringFormat("{}#{}", unit->GetName(), creature->GetSpawnId())
                   : unit->GetName();
    }

    // The nearest creature that holds the member in combat, a fight before one that evades where it stands.
    Held HeldBy(Player* member, Unit*& holder)
    {
        holder = nullptr;
        if (!member->IsInCombat())
            return Held::Clear;
        Held held = Held::Nothing;
        for (auto const& [guid, ref] : member->GetCombatManager().GetPvECombatRefs())
        {
            Unit* const other = ref ? ref->GetOther(member) : nullptr;
            if (!other || !other->IsAlive() || other->GetMap() != member->GetMap() ||
                member->GetExactDistSq(other) > DC_ENGAGEMENT_RADIUS * DC_ENGAGEMENT_RADIUS)
                continue;
            Held const kind =
                other->GetCombatManager().IsInEvadeMode() && !other->isMoving() ? Held::Spot : Held::Fight;
            if (!holder || (kind == Held::Fight && held == Held::Spot) ||
                (kind == held && member->GetExactDistSq(other) < member->GetExactDistSq(holder)))
            {
                holder = other;
                held = kind;
            }
        }
        return held;
    }

    std::string MemberWord(Player* member, Held held, Unit* holder)
    {
        std::string text = Acore::StringFormat("{} hp {:.0f}", member->GetName(), member->GetHealthPct());
        if (member->GetMaxPower(POWER_MANA) > 0)
            text += Acore::StringFormat(" mana {:.0f}", member->GetPowerPct(POWER_MANA));
        if (held == Held::Clear)
            return text + " clear";
        if (!holder)
            return text + " flagged, no holder in range";
        text += Acore::StringFormat(" held by {} {:.1f}yd evading {} moving {} on {}", UnitWord(holder),
                                    member->GetExactDist(holder), holder->GetCombatManager().IsInEvadeMode(),
                                    holder->isMoving(), UnitWord(holder->GetVictim()));
        if (held == Held::Spot)
            text += Acore::StringFormat(" ({})", DcHoldTrace::ActWord(member, holder));
        return text;
    }
}

std::string DcHoldTrace::ActWord(Player* member, Unit* enemy)
{
    PlayerbotAI* const ai = member ? GET_PLAYERBOT_AI(member) : nullptr;
    if (!ai || !enemy)
        return "-";
    AiObjectContext* const ctx = ai->GetAiObjectContext();
    LastSpellCast const& cast = ctx->GetValue<LastSpellCast&>("last spell cast")->Get();
    Pet* const pet = member->GetPet();
    return Acore::StringFormat(
        "victim {} target {} last spell {} {}s ago{}, pet on {}, it is on {}", UnitWord(member->GetVictim()),
        UnitWord(ctx->GetValue<Unit*>("current target")->Get()), cast.id,
        cast.id ? static_cast<int64>(GameTime::GetGameTime().count() - cast.timer) : -1,
        cast.id && cast.target == enemy->GetGUID() ? " at it" : "", pet ? UnitWord(pet->GetVictim()) : "none",
        UnitWord(enemy->GetVictim()));
}

void DcHoldTrace::Note(Player* leader)
{
    PlayerbotAI* const ai = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
    if (!ai || !leader->IsAlive())
        return;
    AiObjectContext* const ctx = ai->GetAiObjectContext();
    DcHoldTraceRules::Watch& watch = DcRun::Of(ctx).holdTrace;
    uint32 const now = getMSTime();
    if (!DcHoldTraceRules::SampleDue(watch, now))
        return;

    // The grace latches are read, not run: MayDrive and IsPhantomFlag would arm them.
    DcApproachState const& appr = ctx->GetValue<DcApproachState&>(DcKey::ApproachState)->Get();
    auto const graceOver = [now](uint32 since)
    {
        return since && DcStampReached(since, now) && now - since >= DC_FLAGGED_NO_ENGAGE_GRACE_MS;
    };
    DcPullContext const& pull = ctx->GetValue<DcPullContext&>(DcKey::PullContext)->Get();
    bool const engaged = DcCombatFlag::AnyPartyEngagement(leader);
    bool const phantom = !engaged && DcCombatFlag::AnyPartyCombatFlag(leader) && !DcNoFight::RestCanBeMet(leader) &&
                         graceOver(appr.partyFlaggedNoEngageSinceMs);
    bool const smartRest = DcSmartRest::Enabled(leader);
    bool const floors = !phantom && !smartRest && !DcRun::Of(ctx).musterRestOverride;
    float const minHp = floors ? DcPartyState::RestMinHpPct(leader) : 0.0f;
    float const minMp = floors ? DcPartyState::RestMinMpPct(leader) : 0.0f;
    DcPartyState::SpreadGate const spread = DcPartyState::GetSpreadGate(leader, ctx);

    DcHoldTraceRules::Reads in;
    in.leaderFlagged = leader->IsInCombat();
    in.partyEngaged = engaged;
    in.combatEngine = ai->GetState() == BOT_STATE_COMBAT;
    in.graceOver = graceOver(appr.flaggedNoEngageSinceMs) || DcNoFight::HeldOnly(leader);
    in.scoutHold = pull.HasCamp() && ctx->GetValue<bool>(DcKey::PullMode)->Get() &&
                   pull.ScoutAggroHolding(now, DC_PULL_SCOUT_AGGRO_HOLD_MS);
    in.maneuver = DcLeaderSignal::IsPullPhaseHolding(static_cast<uint32>(pull.phase));
    in.rez = DcRezRecovery::IsPending(leader);
    in.handIn = DcPartyState::IsAnyPartyMemberHandingIn(leader);
    in.loot = ctx->GetValue<bool>(DcKey::Stock::HasAvailableLoot)->Get() ||
              ctx->GetValue<bool>(DcKey::Stock::CanLoot)->Get() || DcPartyState::IsAnyPartyMemberLooting(leader);
    in.partyReady =
        DcPartyState::IsPartyReady(leader, minHp, minMp, spread.maxSpread, spread.anchor, spread.maxTankGap) &&
        !(smartRest && DcSmartRest::IsLatched(leader));
    in.away = DcRun::Of(ctx).awayAnswer == DcWipeRules::Answer::Wait;
    Gate const gate = DcHoldTraceRules::GateOf(in);

    uint64 digest = DcHoldTraceRules::Mix(DcHoldTraceRules::kDigestSeed, Held::Clear, 0);
    std::string members;
    auto const add = [&](Player* member)
    {
        Unit* holder = nullptr;
        Held const held = HeldBy(member, holder);
        digest = DcHoldTraceRules::Mix(digest, held, holder ? holder->GetGUID().GetRawValue() : 0);
        members += " | " + MemberWord(member, held, holder);
    };
    add(leader);
    if (Group* const group = leader->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* const member = ref->GetSource();
                member && member != leader && member->IsAlive() && member->FindMap() == leader->FindMap())
                add(member);

    if (!DcHoldTraceRules::Step(watch, now, gate, digest))
        return;
    std::string waits =
        DcPartyState::DescribePartyNotReady(leader, smartRest ? 0.0f : DcPartyState::RestMinHpPct(leader),
                                            smartRest ? 0.0f : DcPartyState::RestMinMpPct(leader), spread.maxSpread,
                                            spread.anchor, spread.maxTankGap);
    if (smartRest && DcSmartRest::IsLatched(leader))
        waits += (waits.empty() ? "" : "; ") + DcSmartRest::DescribeWait(leader);
    if (gate == Gate::Loot)
    {
        std::string const who = DcPartyState::DescribePartyLooting(leader);
        waits = (who.empty() ? "own loot" : who) + (waits.empty() ? "" : "; ") + waits;
    }
    Engine* const engine = ai->GetCurrentEngine();
    LOG_INFO("playerbots.dungeonclear",
             "[DC:{}] hold: gate {} for {:.1f}s (before: {} for {:.1f}s), at ({:.1f},{:.1f},{:.1f}), engine {} last "
             "tried '{}', own grace {:.1f}s, party grace {:.1f}s, waits on [{}]{}",
             leader->GetName(), DcHoldTraceRules::GateWord(gate), (now - watch.gateSinceMs) / 1000.0f,
             DcHoldTraceRules::GateWord(watch.before), watch.beforeMs / 1000.0f, leader->GetPositionX(),
             leader->GetPositionY(), leader->GetPositionZ(), in.combatEngine ? "combat" : "non-combat",
             engine ? engine->GetLastTried() : "",
             appr.flaggedNoEngageSinceMs ? (now - appr.flaggedNoEngageSinceMs) / 1000.0f : 0.0f,
             appr.partyFlaggedNoEngageSinceMs ? (now - appr.partyFlaggedNoEngageSinceMs) / 1000.0f : 0.0f,
             waits, members);
}
