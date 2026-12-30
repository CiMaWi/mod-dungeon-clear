/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcRaidMuster.h"

#include "DcRun.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Settings/DcSettings.h"
#include "Ai/Dungeon/DungeonClear/Util/DcMovement.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRaidMusterDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcStatusPublisher.h"
#include "Ai/Dungeon/DungeonClear/Util/DcStrandedDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearUtil.h"
#include "Creature.h"
#include "Engine.h"
#include "EventLog.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "StringFormat.h"
#include "Timer.h"
#include <algorithm>
#include <string>

namespace
{
// --- RAID pre-boss muster (Plan C; see DcRaidMusterDecision.h) -----------

// The muster pushed the rest targets to full so bots actually eat/drink to
// the bars; retract when the rebuff round begins — but never clobber an
// override the player set by hand (we only retract what we applied). Kept
// through the round, it stops it: a stamina buff leaves its target below full,
// and the meal (DcRel::NeedsRest) outranks the buffs and the reply that ends
// the member's window.
void RetractMusterRestOverride(Player* bot, DcRunState& run)
{
    if (!run.musterRestOverride)
        return;
    DcSettings::ResetOverride(bot->GetGUID(), "RestHealthPct");
    DcSettings::ResetOverride(bot->GetGUID(), "RestManaPct");
    run.musterRestOverride = false;
}

void ApplyMusterRestOverride(Player* bot, DcRunState& run)
{
    if (run.musterRestOverride)
        return;
    // A hand-set override outranks the muster: if the player pinned either
    // rest target for this run, leave both alone.
    if (DcSettings::HasOverride(bot->GetGUID(), "RestHealthPct") ||
        DcSettings::HasOverride(bot->GetGUID(), "RestManaPct"))
        return;
    DcSettings::SetOverride(bot->GetGUID(), "RestHealthPct", 100.0, nullptr);
    DcSettings::SetOverride(bot->GetGUID(), "RestManaPct", 100.0, nullptr);
    run.musterRestOverride = true;
}

// One ForceRebuff round: every same-map bot member opens a rebuff window
// (group-variant buffs, reagents, buff-first multiplier — all the stock
// machinery). In a test run with `buffs=1` the worldbuff strategy (simulated
// flasks/food, DcStrategyGate) lands its auras during the same window.
void IssueRebuffRound(Player* bot)
{
    Group* group = bot->GetGroup();
    if (!group)
        return;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || !member->IsAlive() || member->GetMapId() != bot->GetMapId() ||
            (member != bot && DcPartyState::WaitsByOrder(bot, member)))
            continue;
        PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
        if (!memberAI)
            continue;  // humans buff themselves
        if (!memberAI->HasStrategy("force rebuff", BOT_STATE_NON_COMBAT))
            memberAI->ChangeStrategy("+force rebuff", BOT_STATE_NON_COMBAT);
        memberAI->forceRebuff.Begin(/*replyToReadyCheck*/ false);
    }
}

// Close every rebuff window this muster opened. ForceRebuffState::Begin is
// its own 2-minute window, and while it is pending stock buff triggers
// bypass their check intervals and the buff-first multiplier zeroes healing
// out of combat — a window left open outlives the muster and keeps the raid
// buffing into the walk-in and the pull. End() is the off-switch; the
// always-on "force rebuff" strategy stays installed (AiFactory gives it to
// every bot), it simply has nothing pending to drive.
void CancelRebuffRound(Player* bot)
{
    Group* group = bot->GetGroup();
    if (!group)
        return;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member->GetMapId() != bot->GetMapId())
            continue;
        if (PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member))
            memberAI->forceRebuff.End();
    }
}

// A fresh muster for `boss`. What the old one still had open ends with it; a rebuff somebody else asked for goes on.
void BeginAnew(Player* owner, DcRunState& run, uint32 boss)
{
    RetractMusterRestOverride(owner, run);
    if (run.musterPhase == static_cast<uint8>(DcRaidMusterDecision::Phase::Rebuffing))
        CancelRebuffRound(owner);
    run.ArmMuster(boss);
}
}

// Full-stop muster gate: stage the raid at the standoff, top off to full, run
// the rebuff round, THEN release. True while the boss engage must hold this
// tick. 5-man dungeons never enter (raid maps only) — their pre-pull flow
// (Smart Rest bossPull, rest floors) is untouched.
//
// Called from BOTH DungeonClearAtBossTrigger (every tick, so the budgets are
// sampled on wall-clock) and DungeonClearEngageBossAction (the action-side half
// of the guard). Re-entrant within a tick: the phase transitions and their side
// effects — the rest override, the rebuff round, the announcements — all hang
// off `v.phase != before`, so the second call this tick is a pure read.
bool DcRaidMuster::Holds(Player* bot, PlayerbotAI* botAI, AiObjectContext* context,
                         DungeonBossInfo const& next)
{
    Map* const map = bot->GetMap();
    if (!map || !map->IsRaid() || next.kind != DungeonAnchorKind::Boss)
        return false;

    DcRunState& run = DcRun::Of(context);
    uint32 const now = getMSTime();

    Creature* const boss = DcTargeting::GetLiveBoss(bot, context, next.entry);

    // A different boss re-arms a fresh muster (kill/skip/`dc go`), and so does a fight since it began, the release
    // included: it spent health, mana, buffs and the muster's own time. Not the fight that killed him: the next boss
    // arms his own.
    if (run.musterBossEntry != next.entry || (run.musterFought && boss))
        BeginAnew(bot, run, next.entry);

    // Snapshots. Humans are never gated on for staging, and only held to
    // loose margins for topping — a muster must not deadlock on a player
    // who is standing where they mean to stand.
    bool staged = true;
    bool topped = true;
    bool rebuffPending = false;
    std::string buffing;    // who still is, for the log
    uint32 buffingCount = 0;
    uint32 atStandoff = 0;  // the living here within the spread, for the log
    uint32 ahead = 0;       // the living here nearer to the boss than the tank, in place or not, for the log
    float const tankToBoss = boss ? bot->GetExactDist(boss) : 0.0f;
    float nearest = tankToBoss;
    uint32 low = 0;  // the living here under 80% health or mana, for the log
    float const spread = DcSettings::GetFloat(bot, "PartyMaxSpread");
    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || !member->IsAlive() || member->GetMapId() != bot->GetMapId() ||
                (member != bot && DcPartyState::WaitsByOrder(bot, member)))
                continue;
            PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
            bool const isBot = memberAI != nullptr;
            float const hpBar = isBot ? 99.0f : 90.0f;
            float const mpBar = isBot ? 99.0f : 80.0f;
            if (member->GetHealthPct() < hpBar)
                topped = false;
            if (member->GetMaxPower(POWER_MANA) > 0 &&
                member->GetPowerPct(POWER_MANA) < mpBar)
                topped = false;
            if (member->GetHealthPct() < 80.0f ||
                (member->GetMaxPower(POWER_MANA) > 0 && member->GetPowerPct(POWER_MANA) < 80.0f))
                ++low;
            bool const atHand = member == bot || bot->GetDistance(member) <= spread;
            if (atHand)
                ++atStandoff;
            if (float const toBoss = boss ? member->GetExactDist(boss) : tankToBoss; toBoss < tankToBoss)
            {
                ++ahead;
                nearest = std::min(nearest, toBoss);
            }
            if (!isBot)
                continue;
            if (!atHand)
                staged = false;
            if (memberAI->forceRebuff.IsPending())
            {
                rebuffPending = true;
                if (++buffingCount <= 8)
                    buffing += Acore::StringFormat(
                        " {}(class {}, {:.0f}yd off, {} last tried '{}'{}{})", member->GetName(), member->getClass(),
                        bot->GetDistance(member),
                        memberAI->GetState() == BOT_STATE_NON_COMBAT ? "calm" : "fighting",
                        memberAI->GetCurrentEngine() ? memberAI->GetCurrentEngine()->GetLastTried() : "",
                        member->isMoving() ? ", moving" : "",
                        memberAI->forceRebuff.IsBuffPendingThisCycle() ? ", buff work" : "");
            }
        }
    }

    DcRaidMusterDecision::Inputs in;
    in.staged = staged;
    in.topped = topped;
    in.rebuffDone = run.musterRebuffIssuedMs != 0 && !rebuffPending;
    in.nowMs = now;
    in.phaseSinceMs = run.musterPhaseSinceMs;
    in.armedSinceMs = run.musterArmedMs;
    in.restTimeoutMs = DcSettings::GetUInt(bot, "RaidMusterRestTimeoutSecs") * 1000;
    in.rebuffTimeoutMs = DcSettings::GetUInt(bot, "RaidMusterRebuffTimeoutSecs") * 1000;
    // By then the stranded recovery has fetched any member that can be fetched.
    in.gatherTimeoutMs =
        DcSettings::GetUInt(bot, "StrandedRecoveryNoProgressSecs") * 1000 * DcStrandedDecision::kWaitBoundFactor;

    auto const before = static_cast<DcRaidMusterDecision::Phase>(run.musterPhase);
    DcRaidMusterDecision::Verdict const v = DcRaidMusterDecision::Decide(before, in);

    if (v.phase != before)
    {
        run.musterPhase = static_cast<uint8>(v.phase);
        run.musterPhaseSinceMs = now;
        switch (v.phase)
        {
            case DcRaidMusterDecision::Phase::Gathering:
                if (before != DcRaidMusterDecision::Phase::Idle)
                    break;  // a member left again while the raid rested
                // The muster arming for this boss: the arrivals' time runs from here.
                run.musterArmedMs = now;
                // Here and not in the rung that holds the leader: the meal or a loot roll may win this look, and a walk
                // under way would carry him to the boss before the next one
                DcMovement::StopBot(bot, DcMovement::Stop::Hold);
                ApplyMusterRestOverride(bot, run);
                LOG_INFO("playerbots.dungeonclear",
                         "[DC:{}] raid muster: staging at {} — topping the raid "
                         "off to full before the pull ({} in place, boss {:.1f}yd off, {} members nearer, down to "
                         "{:.1f}yd)", bot->GetName(), next.name, atStandoff, tankToBoss, ahead, nearest);
                DcStatusPublisher::SendAddonMessage(
                    botAI, "CHAT	Mustering at " + next.name +
                               " — topping off before the pull.");
                break;
            case DcRaidMusterDecision::Phase::Rebuffing:
                RetractMusterRestOverride(bot, run);
                run.musterRestShort = v.timedOut;
                LOG_INFO("playerbots.dungeonclear",
                         "[DC:{}] raid muster: {}rebuff round for {}, {} in place, {:.1f}s after the muster began",
                         bot->GetName(), v.timedOut ? "(rest timed out) " : "",
                         next.name, atStandoff, getMSTimeDiff(run.musterArmedMs, now) / 1000.0f);
                break;
            case DcRaidMusterDecision::Phase::Ready:
            {
                RetractMusterRestOverride(bot, run);
                char const* const word = DcRaidMusterDecision::ReleaseWord(staged, run.musterRestShort, v.timedOut);
                EventLog::DungeonRun(bot, run.runMap ? run.runMap : map->GetId(), word, next.entry,
                                     getMSTimeDiff(run.musterArmedMs, now) / 1000);
                LOG_INFO("playerbots.dungeonclear",
                         "[DC:{}] raid muster: {} for {}, {} of {} stand mustered — releasing the pull "
                         "(rebuff {:.1f}s, {} under 80% health or mana, boss {:.1f}yd off, {} members nearer, "
                         "down to {:.1f}yd)",
                         bot->GetName(),
                         v.timedOut             ? "rebuff timed out; going with what we have"
                         : !staged              ? "members missing; going with what we have"
                         : run.musterRestShort  ? "rest timed out; going with what we have"
                                                : "raid staged, topped and buffed",
                         next.name, atStandoff, bot->GetGroup() ? bot->GetGroup()->GetMembersCount() : 1u,
                         run.musterRebuffIssuedMs ? getMSTimeDiff(run.musterRebuffIssuedMs, now) / 1000.0f : 0.0f,
                         low, tankToBoss, ahead, nearest);
                if (v.timedOut && buffingCount)
                    LOG_INFO("playerbots.dungeonclear", "[DC:{}] raid muster: {} still buffing:{}", bot->GetName(),
                             buffingCount, buffing);
                break;
            }
            default:
                break;
        }
    }
    if (v.beginRebuff)
    {
        IssueRebuffRound(bot);
        run.musterRebuffIssuedMs = now;
    }
    if (v.cancelRebuff)
        CancelRebuffRound(bot);
    if (v.hold)
        run.musterHeldMs = now ? now : 1;
    return v.hold;
}

bool DcRaidMuster::HeldJustNow(AiObjectContext* context)
{
    // Longer than a slow look, shorter than the time between two of a calm bot's
    static constexpr uint32 kLookMs = 1000;
    uint32 const heldMs = DcRun::Of(context).musterHeldMs;
    return heldMs && getMSTimeDiff(heldMs, getMSTime()) < kLookMs;
}

void DcRaidMuster::Rearm(Player* owner, DcRunState& run)
{
    BeginAnew(owner, run, 0);
}
