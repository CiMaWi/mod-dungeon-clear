/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcWipeActions.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "Ai/Awareness/Awareness.h"
#include "Ai/Awareness/DeadRules.h"
#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonEventTables.h"
#include "Ai/Dungeon/DungeonClear/DcPullContext.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Settings/DcSettings.h"
#include "Ai/Dungeon/DungeonClear/Util/DcAwayTable.h"
#include "Ai/Dungeon/DungeonClear/Util/DcCombatFlag.h"
#include "Ai/Dungeon/DungeonClear/Util/DcExitWalk.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcMovement.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPlayerbotCompat.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunStop.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSmartRest.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"
#include "Ai/Dungeon/DungeonClear/Util/ChunkedPathfinder.h"
#include "Ai/Dungeon/DungeonClear/Util/DcZoneLine.h"
#include "BotTravel.h"
#include "EventLog.h"
#include "Group.h"
#include "GroupPurposeMgr.h"
#include "Log.h"
#include "Map.h"
#include "MotionMaster.h"
#include "MoveSpline.h"
#include "MoveSplineInit.h"
#include "NewRpgStatusEnd.h"
#include "ObjectMgr.h"
#include "Opcodes.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "Timer.h"
#include "WorldPacket.h"
#include "WorldSession.h"

namespace
{
    uint32 Now() { return std::max<uint32>(getMSTime(), 1u); }

    // Two entrances' arrival points within this are one entrance (geometry, not tuning).
    constexpr float kSameArrivalYd = 5.0f;

    // An exit lands beside the entrance it belongs to: 1 to 46 yd on every 5-man door of the world data, while the
    // back doors without an exit of their own are over 600 yd from the nearest landing.
    constexpr float kLandsBesideYd = 50.0f;

    // Every online member of the bot's group is a bot (no player decides for it). A solo bot is no party.
    bool AllBots(Player* bot)
    {
        Group* const group = bot->GetGroup();
        if (!group)
            return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (member && (!GET_PLAYERBOT_AI(member) || DcPlayerbotCompat::IsSelfBot(member)))
                return false;
        }
        return true;
    }

    // The bot's party as its purpose publishes it (groups-3 GC17): one read of the view for one decision.
    struct PurposeSight
    {
        explicit PurposeSight(Player* bot) : view(GroupPurposeMgr::Instance().CurrentView())
        {
            Group const* const group = bot->GetGroup();
            if (!view || !group)
                return;
            auto const found = view->byGroup.find(group->GetGUID().GetCounter());
            if (found != view->byGroup.end())
                purpose = &found->second;
        }

        bool WithPerson() const { return purpose && purpose->run.withPerson; }
        // A raid with a purpose: it runs back (PvE development WPE41, WPE.27). One without (a test run, `dc on` by a
        // person) keeps the entrance regroup.
        bool IsRaid() const { return purpose && purpose->kind == GroupPurposeRules::Kind::Raid; }
        DcWipeRules::Party PartyOf(bool allBots) const { return DcWipeRules::PartyOf(allBots, WithPerson()); }
        uint32 Wipes() const { return purpose ? purpose->run.wipes : 0; }
        // No wipe waits for the person
        bool Answered() const { return !purpose || purpose->run.again; }
        // The party's run was started, so a member that rises alone has an owner to wait for
        bool RunStarted() const { return purpose && purpose->step >= GroupPurposeRules::RUN_STEP; }
        // The member goes into the dungeon, it does not stay outside
        bool Goes(Player const* member) const
        {
            return !purpose || std::find(purpose->stays.begin(), purpose->stays.end(),
                                         member->GetGUID().GetCounter()) == purpose->stays.end();
        }

        std::shared_ptr<GroupPurposeMgr::View const> view;
        GroupPurposeMgr::ViewEntry const* purpose = nullptr;
    };

    // The owner's run rests until the party is back (DcWipeHold).
    void BeginHold(DcRunState& run, uint32 point, uint32 sinceMs, bool endsRun)
    {
        run.paused = true;
        run.pauseReason = "regrouping after a wipe";
        run.pausedDoor = ObjectGuid::Empty;
        run.wipeHold = DcWipeHold{};
        run.wipeHold.active = true;
        run.wipeHold.point = point;
        run.wipeHold.sinceMs = sinceMs;
        run.wipeHold.endsRun = endsRun;
    }

    // The member's own way out of the instance it stands in; the leave rung decides the way, the strip writes `leave`.
    void GiveExit(DcOwnState& mine, Map const* map, uint32 now)
    {
        if (mine.exit)
            return;
        auto exit = std::make_shared<DcExitWalk>();
        exit->map = map->GetId();
        exit->instanceId = map->GetInstanceId();
        exit->sinceMs = now;
        mine.exit = std::move(exit);
    }

    // The bot's group as the table of the members that are away names it (0: none)
    uint32 GroupKey(Player const* bot)
    {
        Group const* const group = bot->GetGroup();
        return group ? group->GetGUID().GetCounter() : 0;
    }

    // The run of the instance has lost its owner for good (DcWipeRules::OwnerGone). One locked lookup.
    bool OwnerGone(Player const* bot, uint32 instanceId, DcWipeRules::Party party)
    {
        return DcWipeRules::OwnerGone(party, DcAwayTable::Of(instanceId, GroupKey(bot)));
    }

    // What the bot's map knows of the run's owner (DcWipeRules::AwayGoesOn): the owner on it, that it is gone, or the
    // away markers of the other members alive there (the same map object: the same thread).
    uint32 WaitGoesOn(Player* bot, bool ownerGone, uint32 now)
    {
        Map const* const map = bot->GetMap();
        Player* const owner = DcLeaderSignal::FindRunOwner(bot);
        std::vector<DcAwayOwner const*> markers;
        if (Group* const group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* const member = ref->GetSource();
                PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
                if (memberAI && member != bot && member->GetMap() == map && member->IsAlive())
                    markers.push_back(&DcRun::Own(memberAI).away);
            }
        return DcWipeRules::AwayGoesOn(owner && owner->GetMap() == map, ownerGone, markers, map->GetInstanceId(), now,
                                       DcWipe::RecoveryMs(bot));
    }

    // The other members in the bot's instance (the same map object: the same thread) as the wipe rules read them; a
    // released ghost is on another map and counts dead.
    std::vector<DcWipeRules::Inside> OthersInside(Player* bot)
    {
        std::vector<DcWipeRules::Inside> others;
        Group* const group = bot->GetGroup();
        if (!group)
            return others;
        Map const* const map = bot->GetMap();
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (!member || member == bot || !member->IsInWorld() || member->GetMap() != map)
                continue;
            PlayerbotAI* const memberAI = GET_PLAYERBOT_AI(member);
            DcWipeRules::Inside inside;
            inside.alive = member->IsAlive();
            inside.marked = memberAI && DcRun::Own(memberAI).away.wiped;
            inside.wayOpen = memberAI && DcRun::Own(memberAI).wipe.active;
            others.push_back(inside);
        }
        return others;
    }

    // Another member stands alive in the bot's instance. `vouching`: only one that can vouch the party lived on while
    // the owner was away (DcWipeRules::AliveInside).
    bool MemberAliveInside(Player* bot, bool vouching) { return DcWipeRules::AliveInside(OthersInside(bot), vouching); }

    // Every bot of the party that lies dead on the bot's map gets its way back after the party's wipe at `sinceMs`
    // (`only`: that one alone). `wiped`: the owner is away, so each also learns that the party died while it was away.
    // The count marked.
    uint32 MarkWays(Player* bot, Map* map, bool leaveAfter, uint32 sinceMs, bool wiped, Player const* only = nullptr)
    {
        std::vector<uint32> marked;
        uint32 owner = 0;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
            if (!memberAI || member->GetMap() != map || member->IsAlive() || (only && member != only))
                continue;
            DcRunState& state = DcRun::Of(memberAI);
            DcOwnState& mine = DcRun::Own(memberAI);
            DcWipeRecovery& way = mine.wipe;
            way = DcWipeRecovery{};
            way.active = true;
            way.leaveAfter = leaveAfter;
            way.map = map->GetId();
            way.instanceId = map->GetInstanceId();
            way.sinceMs = sinceMs;
            if (wiped)
                mine.away.wiped = true;
            marked.push_back(member->GetGUID().GetCounter());
            if (state.enabled)
                owner = marked.back();
        }
        DcAwayTable::SetOut(map->GetInstanceId(), GroupKey(bot), marked, owner, sinceMs);
        return static_cast<uint32>(marked.size());
    }

    // Whoever stands in the bot's instance waits for the run's owner, whose body lies here and will release
    void LivingWaitForOwner(Player* bot, Map* map, uint32 sinceMs)
    {
        Player* const owner = DcLeaderSignal::FindRunOwner(bot);
        if (!owner || !owner->isDead())
            return;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
            if (memberAI && member->IsAlive() && member->GetMap() == map)
                DcRun::Own(memberAI).away = DcAwayOwner{map->GetInstanceId(), sinceMs, false};
        }
    }

    // The owner, risen inside: the away markers on the members on its map are over (same map, same thread).
    void ClearAway(Player* owner)
    {
        Group* const group = owner->GetGroup();
        if (!group)
            return;
        Map const* const map = owner->GetMap();
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
            if (memberAI && member->GetMap() == map)
                DcRun::Own(memberAI).away = DcAwayOwner{};
        }
    }

    // The owner back inside: the boss credits the members on its map kept while it was away (DcWipeRules::
    // MissedCredits), each written once, in the order the bosses fell, as the credit would have written them. Read
    // before ClearAway clears the markers; same map, same thread.
    void WriteMissedBossRows(Player* owner, PlayerbotAI* ownerAI, Map* map)
    {
        Group* const group = owner->GetGroup();
        if (!group)
            return;
        std::vector<DcAwayOwner const*> markers;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
            if (memberAI && member != owner && member->GetMap() == map)
                markers.push_back(&DcRun::Own(memberAI).away);
        }
        std::vector<DcAwayCredit> const missed = DcWipeRules::MissedCredits(markers, map->GetInstanceId());
        if (missed.empty())
            return;
        std::list<DungeonEncounter const*> const* encounters =
            sObjectMgr->GetDungeonEncounterList(map->GetId(), map->GetDifficulty());
        for (DcAwayCredit const& credit : missed)
            DcActionShared::WriteRunBossRow(owner, ownerAI, map, credit.completedMask, encounters, credit.bits);
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] back inside: {} boss credit(s) of its absence written",
                 owner->GetName(), missed.size());
    }

    // === The bodies lie for one that raises itself (dungeons-4 WJ20b) ===

    // The member, a bot, lies dead (no ghost) with a self-resurrection and can raise the others once risen
    bool IsRiser(Player* member)
    {
        return GET_PLAYERBOT_AI(member) && !DcPlayerbotCompat::IsSelfBot(member) && member->isDead() &&
               !member->HasPlayerFlag(PLAYER_FLAGS_GHOST) && member->GetUInt32Value(PLAYER_SELF_RES_SPELL) &&
               DcRezRecovery::CanRaise(member);
    }

    // The risers among the bodies on the bot's map. None where bodies are not held for a resurrection at all
    std::vector<uint32> RisersOf(Player* bot)
    {
        std::vector<uint32> risers;
        if (!DcSettings::GetBool(bot, "PreventBotRelease") || !DcRezRecovery::Enabled(bot))
            return risers;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* const member = ref->GetSource();
                member && member->IsInWorld() && member->GetMap() == bot->GetMap() && IsRiser(member))
                risers.push_back(member->GetGUID().GetCounter());
        return risers;
    }

    // What the bot's map shows of its hold (`without`: a riser that is about to release), and into the hold who stands
    DcWipeRules::RiserFacts LookAtHold(Player* bot, DcWipeHold& hold, Player const* without = nullptr)
    {
        DcWipeRules::RiserFacts facts;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (!member || !member->IsInWorld() || member->GetMap() != bot->GetMap())
                continue;
            if (member->IsAlive())
            {
                facts.aliveInside = true;
                facts.raiserAlive = facts.raiserAlive || DcRezRecovery::CanRaise(member);
                DcWipeRules::NoteStanding(hold, member->GetGUID().GetCounter());
            }
            else if (member != without)
                facts.riserLies = facts.riserLies || IsRiser(member);
        }
        facts.raised = hold.raised;
        return facts;
    }

    // The hold of the bot's party, on its run's owner on the same map (the same thread); null: none goes on
    DcWipeHold* RiserHoldOf(Player* bot)
    {
        if (!bot->GetGroup())
            return nullptr;
        Player* const owner = DcLeaderSignal::FindRunOwner(bot);
        PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
        if (!ownerAI || owner->GetMap() != bot->GetMap())
            return nullptr;
        DcRunState& run = DcRun::Of(ownerAI);
        return run.enabled && run.wipeHold.active && run.wipeHold.riser ? &run.wipeHold : nullptr;
    }

    // The wipe is written and the run rests: the bodies lie for the risers. A way back begun before is over, and so is
    // the wait for an owner that lies here itself
    void BeginRiserHold(Player* bot, Map* map, DcWipeHold& hold, std::vector<uint32> risers)
    {
        hold.riser = true;
        hold.risers = std::move(risers);
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
            if (!memberAI || member->GetMap() != map)
                continue;
            DcOwnState& mine = DcRun::Own(memberAI);
            mine.away = DcAwayOwner{};
            if (!mine.wipe.active)
                continue;
            mine.wipe = DcWipeRecovery{};
            DcAwayTable::Settle(map->GetInstanceId(), GroupKey(bot), member->GetGUID().GetCounter(),
                                DcWipeRules::Away::Back);
        }
    }

    // Nobody is left to raise the dead, or the bound is over: those still dead run back, within the wipe's own bound.
    // Whoever stands inside waits for the run's owner when it is one of them, as a member risen before it does
    void EndRiserHold(Player* bot, Map* map, DcWipeHold& hold, uint32 now)
    {
        hold.riser = false;
        LivingWaitForOwner(bot, map, hold.sinceMs);
        uint32 const marked = MarkWays(bot, map, false, hold.sinceMs, false);
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: nobody inside raises the others after {}s, {} run back",
                 bot->GetName(), (now - hold.sinceMs) / IN_MILLISECONDS, marked);
    }

    // How often a bot asks for its members away: the leader soon after a row is written, the others for a rare end
    constexpr uint32 kAwayAskMs = 250;
    constexpr uint32 kOwnerLeftAskMs = 1000;

    // The members on the leader's map, bodies too (the same map object: the same thread)
    std::vector<DcWipeRules::Standing> PartyInside(Player* leader)
    {
        std::vector<DcWipeRules::Standing> inside;
        Group* const group = leader->GetGroup();
        for (GroupReference* ref = group ? group->GetFirstMember() : nullptr; ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (!member || !member->IsInWorld() || member->GetMap() != leader->GetMap())
                continue;
            inside.push_back({member->GetGUID().GetCounter(), member->IsAlive(), PlayerbotAI::IsTank(member),
                              PlayerbotAI::IsHeal(member)});
        }
        return inside;
    }

    // A pull or an event of the leader is in progress: it is brought to its end, not left half done
    bool FightBegun(Player* leader, PlayerbotAI* leaderAI)
    {
        DcPullContext const& pull = leaderAI->GetAiObjectContext()->GetValue<DcPullContext&>(DcKey::PullContext)->Get();
        return pull.phase != DcPullPhase::Idle || pull.scriptedStage >= 0 ||
               DcRunStop::SequenceOf(leader, leaderAI, false).starts_with("event");
    }

    char const* AnswerWord(DcWipeRules::Answer answer)
    {
        switch (answer)
        {
            case DcWipeRules::Answer::Wait:
                return "waits for a member on its way back, no new fight";
            case DcWipeRules::Answer::Leave:
                return "a member is not coming back and too few are inside: the party leaves";
            default:
                return "goes on";
        }
    }

    // === A raid's wipe (PvE development WPE40, WPE41) ===

    // The raid of the bot, on its raid map, is down (DcWipeRules::RaidDown). A member on another map is only compared.
    bool RaidIsDown(Player* bot)
    {
        Map const* const map = bot->GetMap();
        uint32 size = 0;
        uint32 standing = 0;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* const member = ref->GetSource())
            {
                ++size;
                if (member->IsInWorld() && member->GetMap() == map && member->IsAlive())
                    ++standing;
            }
        return DcWipeRules::RaidDown(standing, size, DcSettings::GetUInt(bot, "RaidWipeFractionPct"),
                                     DcCombatFlag::AnyPartyEngagement(bot));
    }

    // A raid's wipe is counted at the run's target; a boss given up is passed over like `dc skip`. The cursors on it
    // are cleared by the regroup that follows.
    DcWipeRules::RaidNext CountRaidWipe(PlayerbotAI* ownerAI, uint32& boss, uint32& tries)
    {
        AiObjectContext* const ctx = ownerAI->GetAiObjectContext();
        DcRunState& run = DcRun::Of(ownerAI);
        std::optional<DungeonBossInfo> const target =
            ctx->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Get();
        boss = target ? target->entry : 0u;
        uint32 const leftPct = run.bossLeftPct;
        DcWipeRules::RaidNext const next = DcWipeRules::OnRaidWipe(
            run.raidTries, boss, leftPct, run.wayOut.stage != DcWalkOutRules::Stage::NotStarted, tries);
        run.bossLeftPct = DcWipeRules::kUntouchedPct;
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] raid wiped at {} (entry {}): try {} of {}, a boss at {}% -> {}",
                 ownerAI->GetBot()->GetName(), target ? target->name : "no target", boss, tries,
                 DcWipeRules::kRaidTries, leftPct,
                 next == DcWipeRules::RaidNext::TryAgain   ? "try again"
                 : next == DcWipeRules::RaidNext::NextBoss ? "given up, the next boss"
                                                           : "the run ends");
        if (next == DcWipeRules::RaidNext::NextBoss)
        {
            ctx->GetValue<std::unordered_set<uint32>&>(DcKey::Skipped)->Get().insert(boss);
            run.selectedBossEntry = 0u;
            ctx->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Reset();
        }
        return next;
    }

    // What the wipe did to the run
    struct Judged
    {
        uint32 point = 0;  // the place (DcActionShared::RunPoint)
        uint32 there = 0;  // the wipes at the place; a raid's tries at its boss
        DcWalkOutRules::AtWipe atWipe = DcWalkOutRules::AtWipe::Retry;
        DcRunRowRules::End end = DcRunRowRules::End::WipedOut;  // the run's end at AtWipe::EndNow
        char const* reason = "";                                // and what the party is told

        bool Ends() const { return atWipe == DcWalkOutRules::AtWipe::EndNow; }
    };

    // The wipe is counted and its rows written, once per wipe, on the thread of the run's owner. The caller ends the
    // run or begins the hold.
    Judged JudgeWipe(Player* owner, PlayerbotAI* ownerAI, Map* map, DcWipeRules::Party party, bool raid)
    {
        DcRunState& run = DcRun::Of(ownerAI);
        uint32 const runMap = run.runMap ? run.runMap : map->GetId();
        char const* const word = DcRunRowRules::WipeWord(DcRezDecision::Reason::Wipe);
        Judged judged;
        judged.point = DcActionShared::RunPoint(ownerAI, map);
        if (raid)
        {
            uint32 boss = 0;
            DcWipeRules::RaidNext const next = CountRaidWipe(ownerAI, boss, judged.there);
            EventLog::DungeonRun(owner, runMap, word, judged.point, judged.there);
            if (next == DcWipeRules::RaidNext::NextBoss)
                EventLog::DungeonRun(owner, runMap, DcWipeRules::GaveUpWord(), boss, judged.there);
            if (next == DcWipeRules::RaidNext::End)
            {
                // A raid that had cleared all and wiped on its way out is wiped out, as a party is
                bool const cleared = run.wayOut.stage != DcWalkOutRules::Stage::NotStarted &&
                                     run.wayOut.end == DcWalkOutRules::LegEnd::Done;
                judged.atWipe = DcWalkOutRules::AtWipe::EndNow;
                judged.end = cleared ? DcRunRowRules::End::WipedOut : DcRunRowRules::End::Stuck;
                judged.reason = "The raid wiped and does not try again.";
            }
            return judged;
        }
        // A wipe while the party still holds for its retry counts at the same place, so it ends the run. The run's
        // ending wipe: the party regroups, then leaves together (WD.39, DcWalkOutRules *After a wipe*)
        // A wipe at an optional boss gives that boss up; it is not counted against the place
        DcWipeRules::Next const next = DcActionShared::GiveUpOptionalBoss(ownerAI, map, DcOptionalBossRules::Lost::Wipe)
                                           ? DcWipeRules::Next::Recover
                                           : DcWipeRules::OnWipe(run.wipeCount, judged.point);
        judged.atWipe = DcWalkOutRules::OnWipeDecided(
            next == DcWipeRules::Next::End, run.wipeHold.active && run.wipeHold.endsRun, run.wayOut.stage, party);
        judged.there = run.wipeCount.wipes;
        judged.reason = "The party wiped twice at the same place \xe2\x80\x94 dungeon clear ended. Type 'dc on' when "
                        "ready to try again.";
        EventLog::DungeonRun(owner, runMap, word, judged.point);
        return judged;
    }

    // The party is down with its run's owner on the bot's map: the wipe is decided, every body gets its way back, and
    // the run rests or ends. `bot`: whoever saw it first, a body or a raid's survivor.
    void DecideWipe(Player* bot, Map* map, Player* owner, PlayerbotAI* ownerAI, PurposeSight const& sight, bool raid,
                    uint32 now)
    {
        DcRunState& run = DcRun::Of(ownerAI);
        // Nobody rises at the entrance and reads them there: the bosses that fell while the owner was away get their
        // rows. All of a raid run back, whoever could raise itself (recovery-wipes.md RW-20): its bodies lie for nobody
        std::vector<uint32> risers = raid ? std::vector<uint32>{} : RisersOf(bot);
        if (!risers.empty())
        {
            WriteMissedBossRows(owner, ownerAI, map);
            ClearAway(owner);
        }

        Judged const judged =
            JudgeWipe(owner, ownerAI, map, sight.PartyOf(DcActionShared::IsAllBotParty(owner)), raid);
        bool const end = judged.Ends();
        if (end)
            DcActionShared::DisableDungeonClear(ownerAI, judged.reason, judged.end);
        else
            // The run stays enabled and paused: every rung of the driver (pull, advance, the party-died and rez
            // verdicts) holds until the owner's hold resumes it.
            BeginHold(run, judged.point, now, judged.atWipe == DcWalkOutRules::AtWipe::HoldThenLeave);

        if (!end && !risers.empty())
        {
            LOG_INFO("playerbots.dungeonclear",
                     "[DC:{}] party wiped at place {} (wipe {} there) -> {}; the bodies lie for {} that can raise "
                     "itself",
                     owner->GetName(), judged.point, judged.there,
                     run.wipeHold.endsRun ? "the party regroups, then leaves together" : "retry", risers.size());
            BeginRiserHold(bot, map, run.wipeHold, std::move(risers));
            return;
        }

        if (raid)
        {
            // A raid is down with a few left standing: they walk out of an ended run, else they wait where they are
            if (end)
                DcActionShared::BeginLeaving(bot, 0, false);
            else
            {
                DcRezRecovery::ResetRunCursors(ownerAI);  // a survivor may own the run, its pull still open
                LivingWaitForOwner(bot, map, now);
            }
        }

        // Every member on this map (every body: the first one to tick marks before any released) gets its way back.
        uint32 const marked = MarkWays(bot, map, end, now, false);
        LOG_INFO("playerbots.dungeonclear",
                 "[DC:{}] party wiped at place {} (wipe {} there) -> {}; {} member(s) run back", owner->GetName(),
                 judged.point, judged.there,
                 end ? "run ends, members leave after"
                     : (run.wipeHold.endsRun ? "the party regroups, then leaves together" : "retry"),
                 marked);
    }

    // How many stand alive in the owner's instance (the same map object), and whether that is every online member the
    // hold counts (DcWipeRules::HoldCounts). A member on another map is only compared, never read further.
    struct Back
    {
        bool all = true;
        uint32 standing = 0;
    };

    Back BackInside(Player* owner, DcWipeRules::Party party, PurposeSight const& sight)
    {
        Map const* const map = owner->GetMap();
        Group* const group = owner->GetGroup();
        if (!group)
            return {owner->IsAlive(), owner->IsAlive() ? 1u : 0u};
        Back back;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (!member)
                continue;
            bool const isBot = GET_PLAYERBOT_AI(member) && !DcPlayerbotCompat::IsSelfBot(member);
            if (!DcWipeRules::HoldCounts(party, isBot, sight.Goes(member)))
                continue;
            if (member->IsInWorld() && member->GetMap() == map && member->IsAlive())
                ++back.standing;
            else
                back.all = false;
        }
        return back;
    }
}

bool DcWipe::RunsBack(Player* bot)
{
    Map const* const map = bot ? bot->GetMap() : nullptr;
    if (!map || !map->IsDungeon() || map->GetId() == DcOculus::MAP_ID)
        return false;
    PurposeSight const sight(bot);
    return map->IsRaid() ? sight.IsRaid() : DcWipeRules::BotsRunBack(sight.PartyOf(AllBots(bot)));
}

bool DcWipe::NoteRaidWipe(Player* bot)
{
    Map* const map = bot ? bot->GetMap() : nullptr;
    if (!map || !map->IsRaid())
        return false;
    PurposeSight const sight(bot);
    Player* const owner = DcLeaderSignal::FindRunOwner(bot);
    PlayerbotAI* const ownerAI = owner && owner->GetMap() == map ? GET_PLAYERBOT_AI(owner) : nullptr;
    if (!sight.IsRaid() || !ownerAI || !DcRun::Of(ownerAI).enabled || DcRun::Of(ownerAI).wipeHold.active)
        return false;
    DecideWipe(bot, map, owner, ownerAI, sight, true, Now());
    return true;
}

bool DcWipe::RiserHolds(Player* bot)
{
    return bot->isDead() && !bot->HasPlayerFlag(PLAYER_FLAGS_GHOST) && !DcRun::Own(GET_PLAYERBOT_AI(bot)).wipe.active &&
           RiserHoldOf(bot);
}

void DcWipe::RiserReleases(Player* bot)
{
    DcWipeHold* const hold = RiserHoldOf(bot);
    if (!hold)
        return;
    uint32 const now = Now();
    // The hold is the owner's: it goes with it
    if (DcRun::Of(GET_PLAYERBOT_AI(bot)).enabled ||
        DcWipeRules::OnRiserHold(LookAtHold(bot, *hold, bot), hold->sinceMs, now) != DcWipeRules::RiserHold::Held)
        EndRiserHold(bot, bot->GetMap(), *hold, now);
    else
        MarkWays(bot, bot->GetMap(), false, hold->sinceMs, false, bot);
}

bool DcWipe::WithPerson(Player* bot) { return bot && PurposeSight(bot).WithPerson(); }

uint32 DcWipe::RecoveryMs(Player* bot) { return DcSettings::GetUInt(bot, "WipeRecoverSeconds") * IN_MILLISECONDS; }

bool DcWipe::AskAway(PlayerbotAI* botAI)
{
    Player* const bot = botAI->GetBot();
    DcRunState& run = DcRun::Of(botAI);
    DcOwnState& mine = DcRun::Own(botAI);
    uint32 const asked = getMSTime();
    if (run.awayAskedMs && getMSTimeDiff(run.awayAskedMs, asked) < (run.enabled ? kAwayAskMs : kOwnerLeftAskMs))
        return mine.ownerLeft || run.awayAnswer == DcWipeRules::Answer::Leave;
    run.awayAskedMs = std::max<uint32>(asked, 1u);
    mine.ownerLeft = false;

    using DcWipeRules::Answer;
    Map* const map = bot->GetMap();
    Answer answer = Answer::GoOn;
    // A paused run rests anyway; one on its way out waits for nobody
    bool const drives = run.enabled && !run.paused && run.wayOut.stage == DcWalkOutRules::Stage::NotStarted;
    if ((drives || (!run.enabled && !mine.exit)) && map && map->IsDungeon() && map->GetId() != DcOculus::MAP_ID &&
        (!map->IsRaid() || PurposeSight(bot).IsRaid()))
    {
        DcWipeRules::AwayRecord const record = DcAwayTable::Of(map->GetInstanceId(), GroupKey(bot));
        uint32 const now = getMSTime();  // after the copy (DcAwayTable::Of)
        if (run.enabled && !record.rows.empty() && map->IsRaid())
            answer = DcWipeRules::RaidAnswer(record, PartyInside(bot), bot->GetGroup()->GetMembersCount(), now,
                                             RecoveryMs(bot));
        else if (run.enabled && !record.rows.empty())
            answer = DcWipeRules::PartyAnswer(PurposeSight(bot).PartyOf(AllBots(bot)), record, PartyInside(bot), now,
                                              RecoveryMs(bot));
        else if (!run.enabled && record.ownerLeftMs)
            mine.ownerLeft = DcWipeRules::OwnerLeft(PurposeSight(bot).PartyOf(AllBots(bot)), record, now);
    }
    if (answer != run.awayAnswer)
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] members away: {}", bot->GetName(), AnswerWord(answer));
    run.awayAnswer = answer;
    if (answer != Answer::Wait)
        run.awayStopped = false;
    return mine.ownerLeft || answer == Answer::Leave || (answer == Answer::Wait && !run.awayStopped);
}

bool DcWipe::WaitHolds(PlayerbotAI* botAI, std::string const& action)
{
    if (!DcWipeRules::GoesToFight(action))
        return false;
    DcRunState const& run = DcRun::Of(botAI);
    return run.enabled && run.awayAnswer == DcWipeRules::Answer::Wait && !FightBegun(botAI->GetBot(), botAI);
}

void DcWipe::NoteBody(Player* bot, bool heldForRaiser)
{
    Map* const map = bot ? bot->GetMap() : nullptr;
    // The Oculus' wipe, and that of a raid without a purpose, is the entrance regroup's (DcRezRecovery::
    // RegroupAtEntrance): one owner.
    if (!map || !map->IsDungeon() || map->GetId() == DcOculus::MAP_ID)
        return;
    bool const raid = map->IsRaid();
    PlayerbotAI* const botAI = GET_PLAYERBOT_AI(bot);
    if (!botAI || bot->IsAlive() || bot->HasPlayerFlag(PLAYER_FLAGS_GHOST))
        return;

    // Marked already: the first body hands every member on the map its way back with the wipe's stamp; a body on
    // its own way back has its stamp too.
    DcRunState& self = DcRun::Of(botAI);
    DcOwnState& mine = DcRun::Own(botAI);
    DcWipeRecovery const& own = mine.wipe;
    uint32 const now = Now();
    if (own.active && own.instanceId == map->GetInstanceId() &&
        !DcWipeRules::Overdue(own.sinceMs, now, RecoveryMs(bot)))
        return;
    PurposeSight const sight(bot);
    DcWipeRules::Party const party = sight.PartyOf(AllBots(bot));
    if (raid ? !sight.IsRaid() : !DcWipeRules::BotsRunBack(party))
        return;

    // The run's owner on this map (dead too or alive: either way on this thread), or away on its own way back (the
    // marker its body left here). No live run: the stock way (spirit healer), but beside a person the party runs back
    // without one too.
    Player* const owner = DcLeaderSignal::FindRunOwner(bot);
    PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
    bool const ownerHere = ownerAI && owner->GetMap() == map && DcRun::Of(ownerAI).enabled;
    // Whoever dies while the raid regroups runs back within the same hold: no wipe of its own is counted, since the
    // raid has not stood again yet, and the hold's bound ends it
    if (raid && ownerHere && DcRun::Of(ownerAI).wipeHold.active)
    {
        uint32 const sinceMs = DcRun::Of(ownerAI).wipeHold.sinceMs;
        if (bot == owner)
            LivingWaitForOwner(bot, map, sinceMs);
        MarkWays(bot, map, false, sinceMs, false, bot);
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] died while the raid regroups: runs back", bot->GetName());
        return;
    }
    if (DcWipeHold* const hold = RiserHoldOf(bot))
        switch (DcWipeRules::OnRiserHold(LookAtHold(bot, *hold), hold->sinceMs, now))
        {
            case DcWipeRules::RiserHold::Held:
                return;
            case DcWipeRules::RiserHold::RunBack:
                EndRiserHold(bot, map, *hold, now);
                return;
            case DcWipeRules::RiserHold::Wipe:
                break;
        }
    // A body whose marker ran out asks the map as the living do (Execute): the owner may have died after it
    bool const ownerGone = mine.away.sinceMs && OwnerGone(bot, map->GetInstanceId(), party);
    if (mine.away.sinceMs && mine.away.instanceId == map->GetInstanceId() &&
        !DcWipeRules::OwnerMayCome(mine.away, ownerGone, map->GetInstanceId(), now, RecoveryMs(bot)))
        if (uint32 const goesOn = WaitGoesOn(bot, ownerGone, now))
            mine.away.sinceMs = goesOn;
    bool const awayLive = DcWipeRules::OwnerMayCome(mine.away, ownerGone, map->GetInstanceId(), now, RecoveryMs(bot));
    bool const down = raid ? RaidIsDown(bot) : !MemberAliveInside(bot, false);
    switch (DcWipeRules::OnBody(DcWipeRules::RunLive(party, ownerHere, awayLive), !down, heldForRaiser))
    {
        case DcWipeRules::Death::Stock:
        case DcWipeRules::Death::Held:
            return;
        case DcWipeRules::Death::Alone:
        {
            // Its own way back: no row, no hold; the run goes on. The owner's body tells the members on its map that
            // the run waits for it (same map, same thread), so their bodies and the strip keep the run.
            DcWipeRecovery& way = mine.wipe;
            way = DcWipeRecovery{};
            way.active = true;
            way.alone = true;
            way.map = map->GetId();
            way.instanceId = map->GetInstanceId();
            way.sinceMs = now;
            bool const isOwner = ownerHere && owner == bot;
            uint32 const member = bot->GetGUID().GetCounter();
            DcAwayTable::SetOut(map->GetInstanceId(), GroupKey(bot), {member}, isOwner ? member : 0, now);
            if (isOwner)
            {
                // Outside, the owner cannot read the instance: kept for a `wipe all` row on giving up
                way.point = DcActionShared::RunPoint(ownerAI, map);
                way.wipes = sight.Wipes();
                // The run waits for its owner, paused: no rung of the driver runs meanwhile (the terminal rungs read
                // the owner's values, and an owner in its teleport back in reads as a finished dungeon).
                self.paused = true;
                self.pauseReason = "waiting for the run's owner to come back";
                self.pausedDoor = ObjectGuid::Empty;
                for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* const member = ref->GetSource();
                    PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
                    if (memberAI && member != bot && member->GetMap() == map)
                        DcRun::Own(memberAI).away = DcAwayOwner{map->GetInstanceId(), now, false};
                }
            }
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] died short of a wipe: releases on its own way back{}",
                     bot->GetName(), isOwner ? " (the run's owner: the members inside wait for it)" : "");
            return;
        }
        case DcWipeRules::Death::Wipe:
            break;
    }

    if (!ownerHere)
    {
        // The party died while its owner was away: the ways back only; the owner decides the wipe when it rises. A
        // person's party without a run has nobody to decide it: its purpose counts it.
        uint32 const marked = MarkWays(bot, map, false, now, awayLive);
        // A raid's survivors cannot tell the owner that it lived on
        if (raid && awayLive)
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            {
                Player* const member = ref->GetSource();
                PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
                if (memberAI && member->GetMap() == map && member->IsAlive() && DcRun::Own(memberAI).away.sinceMs)
                    DcRun::Own(memberAI).away.wiped = true;
            }
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] party died while {}: {} member(s) run back{}", bot->GetName(),
                 awayLive ? "the run's owner was away" : "no run's owner was here", marked,
                 awayLive ? ", the owner decides" : "");
        return;
    }
    DecideWipe(bot, map, owner, ownerAI, sight, raid, now);
}

bool DungeonClearSelfResurrectAction::Execute(Event event)
{
    if (isUseful() && Awareness::SelfRise(botAI) == AwarenessRules::SelfRiseAct::Rise)
        DcWipe::NoteBody(bot, true);
    return SelfResurrectAction::Execute(event);
}

bool DungeonClearFindCorpseAction::isUseful()
{
    DcWipeRecovery const& way = DcRun::Own(botAI).wipe;
    if (way.active && bot->HasPlayerFlag(PLAYER_FLAGS_GHOST) && bot->GetMapId() != way.map &&
        !bot->InBattleground())
        return true;
    return FindCorpseAction::isUseful();
}

bool DungeonClearFindCorpseAction::Execute(Event event)
{
    if (WalkBack())
        return true;
    return FindCorpseAction::Execute(event);
}

bool DungeonClearFindCorpseAction::GiveUp(char const* why)
{
    DcRunState& run = DcRun::Of(botAI);
    DcOwnState& mine = DcRun::Own(botAI);
    LOG_INFO("playerbots.dungeonclear", "[DC:{}] {}: gives up the run back ({}), takes the spirit healer",
             bot->GetName(), mine.wipe.alone ? "own way back" : "wiped", why);
    // The owner's own run (only the owner's is enabled): it cannot come back, so the run ends here, on its thread.
    // After its own way back the members inside read that in the table and leave (dungeons-4 WJ1a).
    // Another member may be on another thread: only its map id is read.
    bool memberInside = false;
    if (Group* const group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref && !memberInside; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            memberInside = member && member != bot && member->GetMapId() == mine.wipe.map;
        }
    DcWipeRules::Party const party = PurposeSight(bot).PartyOf(AllBots(bot));
    DcWipeRules::GiveUp const giveUp = DcWipeRules::OnGiveUp(party, run.enabled, mine.wipe.alone, memberInside);
    // The party that died while its owner was away gets its row before the run's end row (WF.13)
    if (DcWipeRules::GiveUpWritesWipe(giveUp, mine.wipe.alone))
        EventLog::DungeonRun(bot, run.runMap ? run.runMap : mine.wipe.map,
                             DcRunRowRules::WipeWord(DcRezDecision::Reason::Wipe), mine.wipe.point);
    // Beside a person the run rests until its owner has walked in again; after a wipe it rests already
    if (giveUp == DcWipeRules::GiveUp::Hold && !run.wipeHold.active)
        BeginHold(run, mine.wipe.point, Now(), false);
    DcAwayTable::Settle(mine.wipe.instanceId, GroupKey(bot), bot->GetGUID().GetCounter(), DcWipeRules::Away::GaveUp);
    mine.wipe = DcWipeRecovery{};
    if (giveUp == DcWipeRules::GiveUp::EndWipedOut)
        DcActionShared::DisableDungeonClear(botAI,
                                            "Couldn't get back into the dungeon after the wipe \xe2\x80\x94 dungeon "
                                            "clear ended.",
                                            DcRunRowRules::End::WipedOut);
    else if (giveUp == DcWipeRules::GiveUp::EndFailed)
        DcActionShared::DisableDungeonClear(botAI,
                                            "Couldn't get back into the dungeon after dying \xe2\x80\x94 dungeon "
                                            "clear ended.",
                                            DcRunRowRules::End::Failed, DcRunRowRules::kCauseNoWayBack);
    return false;
}

bool DungeonClearFindCorpseAction::WalkBack()
{
    DcWipeRecovery& way = DcRun::Own(botAI).wipe;
    if (!way.active || !bot->HasPlayerFlag(PLAYER_FLAGS_GHOST) || bot->GetMapId() == way.map ||
        bot->InBattleground())
        return false;
    if (bot->IsBeingTeleported())
        return true;
    uint32 const now = Now();
    bool const over = DcWipeRules::TurnsBack(PurposeSight(bot).PartyOf(AllBots(bot)), bot->GetGroup() != nullptr,
                                             DcAwayTable::Of(way.instanceId, GroupKey(bot)).over);
    if (over || DcWipeRules::Overdue(way.sinceMs, now, DcWipe::RecoveryMs(bot)))
    {
        if (botAI->GetTravel().HoldsGhostTrip())
            RpgStatus::TripEnded(botAI, over ? StatusEnd::Outcome::Abandoned : StatusEnd::Outcome::TimedOut);
        return GiveUp(over ? "the run is over" : "past the deadline");
    }

    // The entrance: the zone line on this map into the run's map nearest the corpse, chosen once.
    AreaTrigger const* at = way.triggerId ? sObjectMgr->GetAreaTrigger(way.triggerId) : nullptr;
    if (!at || at->map != bot->GetMapId())
    {
        at = ChooseEntrance(way.map);
        if (!at)
            return GiveUp("no entrance on this map");
        way.triggerId = at->entry;
        way.triggerSentMs = 0;
        tripFor_ = 0;
        LOG_INFO("playerbots.dungeonclear",
                 "[DC:{}] wiped: the ghost walks back to the entrance (trigger {}, {:.0f} yd)", bot->GetName(),
                 at->entry, bot->GetExactDist(at->x, at->y, at->z));
    }

    if (bot->IsInAreaTriggerRadius(at))
    {
        // There: the trip ends here, or it would outlive the ghost (the resurrection is a far teleport, which keeps a
        // held trip) and the next wipe would resume it.
        if (botAI->GetTravel().HoldsGhostTrip())
            RpgStatus::TripEnded(botAI, StatusEnd::Outcome::Arrived);
        // What a player's client sends on entering the trigger: the core lets a ghost into the instance that holds
        // its corpse and resurrects it there.
        if (way.triggerSentMs && !DcWipeRules::Overdue(way.triggerSentMs, now, DcWipeRules::kTriggerResendMs))
            return true;
        way.triggerSentMs = now;
        WorldPacket packet(CMSG_AREATRIGGER);
        packet << way.triggerId;
        packet.rpos(0);
        bot->GetSession()->HandleAreaTriggerOpcode(packet);
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: at the entrance trigger {} after {}s -> {}", bot->GetName(),
                 way.triggerId, (now - way.sinceMs) / IN_MILLISECONDS,
                 bot->IsBeingTeleported() ? "teleport accepted" : "refused, retrying");
        return true;
    }

    // The walk there is the ghost's trip (pathing-instances PI8): begun here, stepped by "ghost trip held" while this
    // action and the stock one yield, its end read once.
    if (botAI->GetTravel().HoldsGhostTrip())
        return false;
    if (tripFor_ == way.sinceMs)
    {
        if (!tripArrived_)
            if (std::optional<StatusEnd::TripEnd> const end = RpgStatus::TakeGhostTripEnd(botAI))
            {
                tripArrived_ = end->outcome == StatusEnd::Outcome::Arrived;
                // No way there (PI.4): the spirit healer at once. An interrupted trip is begun again below.
                if (!tripArrived_ && end->outcome != StatusEnd::Outcome::Interrupted)
                {
                    std::string const why = std::string("the trip to the entrance ended ") + end->word;
                    return GiveUp(why.c_str());
                }
            }
        if (tripArrived_)
        {
            // Beside the trigger: straight in at the ghost's own height, kept inside the volume (the floor before a
            // door can lie at its very edge). A line, not a path: the centre can lie above the floor or behind a
            // barrier the volume reaches over, and a bot's MovePoint without a way on the mesh orders nothing.
            if (botAI->CanMove() && bot->movespline->Finalized())
            {
                float const reach = 0.9f * (at->radius > 0.0f ? at->radius : at->height / 2.0f);
                float const height = std::clamp(bot->GetPositionZ(), at->z - reach, at->z + reach);
                bot->GetMotionMaster()->Clear();
                Movement::MoveSplineInit init(bot);
                init.MoveTo(at->x, at->y, height, /*generatePath*/ false);
                init.Launch();
            }
            return true;
        }
    }
    tripFor_ = way.sinceMs;
    tripArrived_ = false;
    if (!RpgStatus::BeginGhostTrip(botAI, OutsideOf(at, way.map)))
        return GiveUp("no trip to the entrance can begin here");
    LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: the ghost's trip to the entrance trigger {} begins",
             bot->GetName(), way.triggerId);
    return false;
}

AreaTrigger const* DungeonClearFindCorpseAction::ChooseEntrance(uint32 runMap) const
{
    // A player runs back to the entrance that leads to the corpse: on a map with several entrances (wings, a back
    // door) the one whose arrival point inside lies nearest the corpse; equal ones (two triggers into one arrival
    // point) and an unknown corpse by the ghost's own distance.
    WorldLocation const corpse = bot->GetCorpseLocation();
    bool const corpseThere = corpse.GetMapId() == runMap;
    AreaTrigger const* best = nullptr;
    float bestInside = 0.0f;
    float bestOutside = 0.0f;
    for (AreaTrigger const& entrance : DcZoneLine::EntrancesTo(runMap))
    {
        if (entrance.map != bot->GetMapId())
            continue;
        AreaTriggerTeleport const* const lands = sObjectMgr->GetAreaTriggerTeleport(entrance.entry);
        float const inside =
            corpseThere && lands ? corpse.GetExactDist(lands->target_X, lands->target_Y, lands->target_Z) : 0.0f;
        float const outside = bot->GetExactDist(entrance.x, entrance.y, entrance.z);
        bool const better = !best || inside < bestInside - kSameArrivalYd ||
                            (inside <= bestInside + kSameArrivalYd && outside < bestOutside);
        if (better)
        {
            best = &entrance;
            bestInside = inside;
            bestOutside = outside;
        }
    }
    return best;
}

WorldPosition DungeonClearFindCorpseAction::OutsideOf(AreaTrigger const* entrance, uint32 runMap) const
{
    WorldPosition best(entrance->map, entrance->x, entrance->y, entrance->z);
    float bestYd = kLandsBesideYd;
    for (auto const& [triggerId, teleport] : sObjectMgr->GetAllAreaTriggerTeleports())
    {
        if (teleport.target_mapId != entrance->map)
            continue;
        AreaTrigger const* const exit = sObjectMgr->GetAreaTrigger(triggerId);
        if (!exit || exit->map != runMap)
            continue;
        WorldPosition const landing(teleport.target_mapId, teleport.target_X, teleport.target_Y, teleport.target_Z);
        float const yd = landing.GetExactDist(entrance->x, entrance->y, entrance->z);
        if (yd > bestYd)
            continue;
        best = landing;
        bestYd = yd;
    }
    return best;
}

bool DungeonClearWipeRecoveryTrigger::IsActive()
{
    if (!bot || !bot->IsAlive())
        return false;
    DcRunState const& run = DcRun::Of(context);
    DcOwnState const& mine = DcRun::Own(context);
    bool const asks = DcWipe::AskAway(botAI);
    return asks || mine.wipe.active || (run.enabled && run.wipeHold.active) || mine.away.sinceMs != 0;
}

void DungeonClearWipeRecoveryAction::LeaveShortHanded()
{
    DcRun::Of(context).awayAnswer = DcWipeRules::Answer::GoOn;
    DcRezRecovery::ResetRunCursors(botAI);
    if (DcWalkOutRules::Leg leg; DcActionShared::ChoosePartyDoor(bot, leg))
    {
        DcActionShared::BeginWayOut(botAI, leg, DcWalkOutRules::LegEnd::ShortHanded);
        return;
    }
    DcActionShared::DisableDungeonClear(botAI, DcActionShared::kReasonShortHanded, DcRunRowRules::End::Failed,
                                        DcRunRowRules::kCauseShortHanded);
    DcActionShared::BeginLeaving(bot, 0, false);  // the door was asked for just now
}

void DungeonClearWipeRecoveryAction::Risen(DcWipeRecovery const& way, Map* map, uint32 now)
{
    DcRunState& run = DcRun::Of(context);
    DcOwnState& mine = DcRun::Own(context);
    bool const owner = run.enabled;
    uint32 const seconds = (now - way.sinceMs) / IN_MILLISECONDS;
    // The run is live for the owner (its own flag); a member cannot see an owner away on another map, so it keeps to
    // the run and its away marker's bound decides. The owner counts only members that did not die while it was away;
    // beside a person its purpose's count of wipes tells it.
    PurposeSight const sight(bot);
    bool aliveInside = MemberAliveInside(bot, owner);
    if (owner)
        aliveInside = DcWipeRules::LivedOn(sight.PartyOf(AllBots(bot)), aliveInside, way.wipes, sight.Wipes());
    // A member risen without the owner waits for it, bounded, and keeps for it whether the party died meanwhile: nobody
    // alive inside can vouch that it lived on (dungeons WD23-ii). Beside a person only once the run was started.
    auto const waitForOwner = [&]
    {
        if (sight.WithPerson() && !sight.RunStarted())
            return;
        bool const ownerGone = OwnerGone(bot, map->GetInstanceId(), sight.PartyOf(AllBots(bot)));
        DcWipeRules::WaitForOwner(mine.away, map->GetInstanceId(), WaitGoesOn(bot, ownerGone, now), way.sinceMs, now,
                                  DcWipeRules::PartyDiedMeanwhile(OthersInside(bot)));
    };
    switch (DcWipeRules::OnRisen(owner, way.alone, true, way.leaveAfter, aliveInside))
    {
        case DcWipeRules::Rise::Leave:
            // The run ended at this wipe: WD3a's way out (the leave rung decides the way, the strip writes `leave`).
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: risen inside after {}s, leaves the instance",
                     bot->GetName(), seconds);
            GiveExit(mine, map, now);
            return;
        case DcWipeRules::Rise::Hold:
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: risen inside after {}s", bot->GetName(), seconds);
            // The owner may be on its way back still, or give up: the wait ends when it is inside (Execute). The
            // owner writes the bosses that fell on an earlier absence of it, before the next pull.
            if (owner)
            {
                WriteMissedBossRows(bot, botAI, map);
                ClearAway(bot);
            }
            else
                waitForOwner();
            return;
        case DcWipeRules::Rise::Rejoin:
        {
            Player* const runOwner = owner ? bot : DcLeaderSignal::FindRunOwner(bot);
            PlayerbotAI* const ownerAI = runOwner ? GET_PLAYERBOT_AI(runOwner) : nullptr;
            bool const ownerHere = ownerAI && runOwner->GetMap() == map && DcRun::Of(ownerAI).enabled;
            // Back: an owner whose ghost has just come in, or risen but its rise not handled yet, still decides the
            // wipe as it rises (dungeons WD23-ii)
            bool const ownerInside =
                ownerHere && DcWipeRules::OwnerBackInside(runOwner->IsAlive(), DcRun::Own(ownerAI).wipe.active);
            uint32 const point = ownerHere ? DcActionShared::RunPoint(ownerAI, map) : 0;
            // The bosses the members killed meanwhile get their rows first (they fell before this row).
            if (owner)
                WriteMissedBossRows(bot, botAI, map);
            EventLog::DungeonRun(bot, owner && run.runMap ? run.runMap : way.map, DcWipeRules::BackWord(), point);
            if (owner)
            {
                // The members inside stop waiting; the run goes on from where the party stands.
                ClearAway(bot);
                // Dead once more while the party regrouped after a wipe: the regroup goes on instead.
                if (DcWipeRules::HoldGoesOn(run.wipeHold))
                    run.pauseReason = "regrouping after a wipe";
                else
                    run.OnResume();
                DcRezRecovery::ResetRunCursors(botAI);
            }
            else if (!ownerInside)
                waitForOwner();
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] own way back: risen inside after {}s -> back{}",
                     bot->GetName(), seconds, owner || ownerInside ? "" : " (waits for the run's owner)");
            return;
        }
        case DcWipeRules::Rise::Wipe:
        {
            // The party died while the owner was away: the wipe is decided now, on the owner's own thread.
            // A boss the members killed before they died gets its rows first.
            WriteMissedBossRows(bot, botAI, map);
            Judged const judged =
                JudgeWipe(bot, botAI, map, sight.PartyOf(DcActionShared::IsAllBotParty(bot)), map->IsRaid());
            bool const end = judged.Ends();
            ClearAway(bot);
            LOG_INFO(
                "playerbots.dungeonclear",
                "[DC:{}] own way back: risen inside after {}s, the party died meanwhile at place {} -> {}",
                bot->GetName(), seconds, judged.point,
                end ? "run ends"
                    : (judged.atWipe == DcWalkOutRules::AtWipe::HoldThenLeave ? "regroup, then leave together"
                                                                              : "retry"));
            if (end)
            {
                DcActionShared::DisableDungeonClear(botAI, judged.reason, judged.end);
                DcActionShared::BeginLeaving(bot);
                return;
            }
            BeginHold(run, judged.point, now, judged.atWipe == DcWalkOutRules::AtWipe::HoldThenLeave);
            return;
        }
    }
}

bool DungeonClearWipeRecoveryAction::Execute(Event /*event*/)
{
    DcRunState& run = DcRun::Of(context);
    DcOwnState& mine = DcRun::Own(context);
    Map* const map = bot->GetMap();
    if (!bot->IsAlive() || !map)
        return false;
    uint32 const now = Now();

    // A member risen inside its run's instance is back. When the run ended at this wipe, it leaves (WD3a's way out;
    // the leave rung decides the way and the strip writes the `leave` row).
    if (mine.wipe.active)
    {
        DcWipeRecovery const way = mine.wipe;
        bool const inside = map->GetId() == way.map && map->GetInstanceId() == way.instanceId;
        // Alive anywhere else: the way back is over (risen by the healer, or in another instance).
        mine.wipe = DcWipeRecovery{};
        DcAwayTable::Settle(way.instanceId, GroupKey(bot), bot->GetGUID().GetCounter(),
                            inside ? DcWipeRules::Away::Back : DcWipeRules::Away::GaveUp);
        if (inside)
            Risen(way, map, now);
        else if (map->GetId() == way.map &&
                 DcWipeRules::LeavesOtherCopy(PurposeSight(bot).PartyOf(AllBots(bot)), bot->GetGroup() != nullptr))
        {
            // Another copy of the dungeon: no party of its run comes here
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] way back: risen in another instance, leaves it",
                     bot->GetName());
            GiveExit(mine, map, now);
        }
    }

    // A member alive inside while its run's owner is away on its own way back: the owner back inside ends the wait;
    // once the owner gave up or the run is over, at the latest past the bound, the member leaves (WD.23's walk out),
    // never beside a person, nor while the owner is on the map; the bound also not while another member inside waits
    // for a later death of the owner (dungeons WJ1c).
    if (mine.away.sinceMs && !run.enabled)
    {
        Player* const owner = DcLeaderSignal::FindRunOwner(bot);
        PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
        DcWipeRules::Party const party = PurposeSight(bot).PartyOf(AllBots(bot));
        bool const ownerGone = OwnerGone(bot, mine.away.instanceId, party);
        // Back once its rise is handled: the marks stay for that rise to read (dungeons WD23-ii)
        if (ownerAI && owner->GetMap() == map &&
            DcWipeRules::OwnerBackInside(owner->IsAlive(), DcRun::Own(ownerAI).wipe.active))
            DcWipeRules::EndAwayWait(mine.away);  // kept boss credits stay for the owner's rise to write
        else if (DcWipeRules::AwayWaitEnds(
                     party, DcWipeRules::OwnerMayCome(mine.away, ownerGone, map->GetInstanceId(), now,
                                                      DcWipe::RecoveryMs(bot))))
        {
            bool const inside = map->GetInstanceId() == mine.away.instanceId;
            uint32 const goesOn = inside ? WaitGoesOn(bot, ownerGone, now) : 0;
            if (goesOn)
                mine.away.sinceMs = goesOn;
            else
                mine.away = DcAwayOwner{};
            if (inside && !goesOn)
            {
                LOG_INFO("playerbots.dungeonclear", "[DC:{}] the run's owner never came back{}: leaves the instance",
                         bot->GetName(), ownerGone ? " (it gave up, or the run is over)" : "");
                if (bot->GetGroup())
                    DcActionShared::BeginLeaving(bot);
                else
                    GiveExit(mine, map, now);  // the party is gone too: nobody else to hand a way out
                return true;
            }
        }
    }

    // The run's owner left the instance and the run ended with it (dungeons-4 WJ1b): the others follow
    if (mine.ownerLeft && !run.enabled && !mine.exit)
    {
        mine.ownerLeft = false;
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] the run's owner left the instance: the members leave too",
                 bot->GetName());
        DcActionShared::BeginLeaving(bot);
        return true;
    }
    if (run.enabled && !run.paused && !run.wipeHold.active)
    {
        if (run.awayAnswer == DcWipeRules::Answer::Leave)
        {
            LeaveShortHanded();
            return true;
        }
        // The wait begins: the walk to the next fight ends here, once, so the steps to loot and to a meal go on
        if (run.awayAnswer == DcWipeRules::Answer::Wait && !run.awayStopped && !FightBegun(bot, botAI))
        {
            run.awayStopped = true;
            DcMovement::StopBot(bot, DcMovement::Stop::Hold);
            return true;
        }
    }

    if (!run.enabled || !run.wipeHold.active)
        return false;

    // The last one raised has no body beside it that would see it stand
    if (run.wipeHold.riser && bot->GetGroup())
        LookAtHold(bot, run.wipeHold);

    // The owner's hold: all back and the wait passed -> retry; members missing past the deadline -> the run ends, a
    // raid's only with too few inside. Beside a person neither happens before its purpose has the person's answer.
    PurposeSight const sight(bot);
    DcWipeRules::Party const party = sight.PartyOf(DcActionShared::IsAllBotParty(bot));
    bool const raid = map->IsRaid();
    Back const back = BackInside(bot, party, sight);
    if (!back.all)
        run.wipeHold.allBackSinceMs = 0;
    else if (!run.wipeHold.allBackSinceMs)
        run.wipeHold.allBackSinceMs = now;
    uint32 const waitMs = DcSettings::GetUInt(bot, "WipeRetrySeconds") * IN_MILLISECONDS;
    uint32 const point = run.wipeHold.point;
    uint32 const runMap = run.runMap ? run.runMap : map->GetId();
    uint32 const size = bot->GetGroup() ? bot->GetGroup()->GetMembersCount() : 1u;
    DcWipeRules::Hold const step =
        raid ? DcWipeRules::RaidHoldStep(back.all, back.standing, size, run.wipeHold.allBackSinceMs,
                                         run.wipeHold.sinceMs, now, waitMs, DcWipe::RecoveryMs(bot))
             : DcWipeRules::HoldStep(back.all, run.wipeHold.allBackSinceMs, run.wipeHold.sinceMs, now, waitMs,
                                     DcWipe::RecoveryMs(bot));
    // The run ends at this hold (its wipe ended it, or members stayed missing): the party leaves together when the
    // leader finds a door (WD.39, DcWalkOutRules *After a wipe*)
    bool const retryDue = step == DcWipeRules::Hold::Retry;
    bool const missing = step == DcWipeRules::Hold::End;
    DcWalkOutRules::Leg leg;
    bool const asked =
        DcWalkOutRules::AsksDoorAfterHold(retryDue, missing, run.wipeHold.endsRun, run.wayOut.stage, party);
    uint32 const door = asked && DcActionShared::ChoosePartyDoor(bot, leg) ? leg.door : 0;
    switch (DcWalkOutRules::OnHoldStep(retryDue, missing, run.wipeHold.endsRun, run.wayOut.stage, party, door,
                                       sight.Answered()))
    {
        case DcWalkOutRules::AfterHold::LeaveTogether:
            LOG_INFO("playerbots.dungeonclear",
                     "[DC:{}] wiped: {} after {}s -> the run ends, the party leaves together", bot->GetName(),
                     missing ? "members still missing" : "all back", (now - run.wipeHold.sinceMs) / IN_MILLISECONDS);
            run.wipeHold = DcWipeHold{};
            run.OnResume();
            DcRezRecovery::ResetRunCursors(botAI);
            DcActionShared::BeginWayOut(botAI, leg, DcWalkOutRules::LegEnd::WipedOut);
            return true;
        case DcWalkOutRules::AfterHold::Retry:
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: {} after {}s, {} of {} inside -> retry at place {}",
                     bot->GetName(), back.all ? "all back" : "members still missing",
                     (now - run.wipeHold.sinceMs) / IN_MILLISECONDS, back.standing, size, point);
            // An owner that gave up its way back and walked in has not read the members' markers at a rise
            if (party == DcWipeRules::Party::Person)
            {
                WriteMissedBossRows(bot, botAI, map);
                ClearAway(bot);
            }
            run.wipeHold = DcWipeHold{};
            run.OnResume();
            DcRezRecovery::ResetRunCursors(botAI);
            if (DcSmartRest::Enabled(bot))
                DcSmartRest::BeginRest(run);
            EventLog::DungeonRun(bot, runMap, DcWipeRules::RetryWord(), point, raid ? back.standing : 0u);
            return true;
        case DcWalkOutRules::AfterHold::End:
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: {} after {}s -> run ends", bot->GetName(),
                     missing ? "members still missing" : "all back, no way out of the party's",
                     (now - run.wipeHold.sinceMs) / IN_MILLISECONDS);
            run.wipeHold = DcWipeHold{};
            DcActionShared::DisableDungeonClear(botAI,
                                                missing ? "Not everyone made it back after the wipe \xe2\x80\x94 "
                                                          "dungeon clear ended."
                                                        : "The party wiped twice at the same place \xe2\x80\x94 "
                                                          "dungeon clear ended. Type 'dc on' when ready to try again.",
                                                DcRunRowRules::End::WipedOut);
            // Asked at this hold and none found: the members' walk does not ask again
            DcActionShared::BeginLeaving(bot, 0, !asked);
            return true;
        default:
            return false;
    }
}
