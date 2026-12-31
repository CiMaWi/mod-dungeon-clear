/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcRunStop.h"

#include <algorithm>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "Creature.h"
#include "DcStrategyGate.h"
#include "DungeonCatalog.h"
#include "DungeonRunMgr.h"
#include "EventLog.h"
#include "Group.h"
#include "GroupMgr.h"
#include "GroupPurposeMgr.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "Timer.h"

#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonEventRegistry.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcExitWalk.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPartyRunRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPartyState.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPlayerbotCompat.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRecord.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcStatusPublisher.h"
#include "Ai/Dungeon/DungeonClear/Util/DcStopRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.h"

namespace
{
    Group* GroupOf(uint32 asker)
    {
        GroupPurposeRules::Purpose const* const purpose = GroupPurposeMgr::Instance().ByAsker(asker);
        return purpose && purpose->group ? sGroupMgr->GetGroupByGUID(purpose->group) : nullptr;
    }

    // World thread, as every hook below: the owner may be outside (DcRecord::Driven).
    // The member bot whose run is enabled: the run's owner (one run per party; DcOnAction moves it, never copies it)
    Player* OwnerOf(uint32 asker)
    {
        Group* const group = GroupOf(asker);
        if (!group)
            return nullptr;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
            if (memberAI && DcRecord::Driven(memberAI).enabled)
                return member;
        }
        return nullptr;
    }

    // The run's instance: the map of a member standing in the run's dungeon (the owner may be a ghost elsewhere)
    Map* RunMapOf(Player* owner, uint32 runMap)
    {
        if (owner->GetMap() && owner->GetMap()->IsDungeon() && owner->GetMapId() == runMap)
            return owner->GetMap();
        if (Group* const group = owner->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* const member = ref->GetSource(); member && member->IsInWorld() && member->GetMap() &&
                                                             member->GetMap()->IsDungeon() &&
                                                             member->GetMapId() == runMap)
                    return member->GetMap();
        return nullptr;
    }

    DungeonRunMgr::DriverFacts Facts(uint32 asker)
    {
        DungeonRunMgr::DriverFacts facts;
        Player* const owner = OwnerOf(asker);
        if (!owner)
            return facts;
        PlayerbotAI* const ownerAI = GET_PLAYERBOT_AI(owner);
        DcRunState const& run = DcRecord::Driven(ownerAI);
        facts.sequenceName = DcRunStop::SequenceOf(owner, ownerAI, run, true);
        facts.sequence = !facts.sequenceName.empty();
        facts.boundaryHolds =
            DungeonEventRegistry::StopBoundaryHolds(RunMapOf(owner, run.runMap ? run.runMap : owner->GetMapId()));
        return facts;
    }

    void Hold(uint32 asker)
    {
        Player* const owner = OwnerOf(asker);
        if (!owner)
            return;
        DcRecord::Driven(GET_PLAYERBOT_AI(owner)).drain = true;
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] the server is stopping: the run of asker {} holds",
                 owner->GetName(), asker);
    }

    void Unhold(uint32 asker)
    {
        Player* const owner = OwnerOf(asker);
        if (!owner)
            return;
        DcRunState& run = DcRecord::Driven(GET_PLAYERBOT_AI(owner));
        run.drain = false;
        // Only the drain's own pause is lifted: a wipe's hold or a door's pause keeps its own exit
        if (run.paused && run.pauseReason == DcRunStop::DRAIN_REASON)
            run.OnResume();
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] the stop was called off: the run of asker {} goes on",
                 owner->GetName(), asker);
    }

    std::string ExportProgress(uint32 asker)
    {
        Player* const owner = OwnerOf(asker);
        if (!owner)
            return std::string();  // unreadable: the resume refuses it and the run ends `refused`
        PlayerbotAI* const ownerAI = GET_PLAYERBOT_AI(owner);
        return DcStopRules::Export(DcRunStop::NoteOf(ownerAI->GetAiObjectContext(), DcRecord::Driven(ownerAI)));
    }

    // The run goes on from its record: the start as the party's own start does it (StartPartyRun, the wing of the
    // purpose's catalogue target), with no second `start` row; then the carried progress over the sets that start
    // cleared, less the marks of steps flagged to redo after a reload. False, before any start, when the progress
    // cannot be read, no member stands in the record's instance or the start is refused: the coordinator then ends
    // the run `refused` and walks its members out. The coordinator's checks passed: every member online, alive and
    // in the instance.
    bool Resume(uint32 asker, DungeonRunRules::Record const& record)
    {
        DcStopRules::Progress progress;
        if (!DcStopRules::Parse(record.progress, record.version, progress))
        {
            LOG_WARN("playerbots.dungeonclear",
                     "Dungeon run of asker {}: its saved progress (version {}) cannot be read", asker, record.version);
            return false;
        }
        Group* const group = GroupOf(asker);
        Player* member = nullptr;
        if (group)
            for (GroupReference* ref = group->GetFirstMember(); ref && !member; ref = ref->next())
                if (Player* const candidate = ref->GetSource(); candidate && candidate->IsInWorld() &&
                                                                candidate->GetMapId() == record.map &&
                                                                candidate->GetInstanceId() == record.instance)
                    member = candidate;
        if (!member)
        {
            LOG_WARN("playerbots.dungeonclear", "Dungeon run of asker {}: no member stands in instance {} of map {}",
                     asker, record.instance, record.map);
            return false;
        }

        // A member that logged in inside gets the run's strategies now, not at the next sweep
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* const each = ref->GetSource(); each && each->IsInWorld())
                DcStrategyGate::Reconcile(each);

        GroupPurposeRules::Purpose const* const purpose = GroupPurposeMgr::Instance().ByAsker(asker);
        std::shared_ptr<DungeonCatalog::Catalogue const> const catalogue = DungeonCatalog::Current();
        DungeonCatalog::Entry const* const entry =
            catalogue && purpose && purpose->target ? catalogue->FindAny(purpose->target) : nullptr;
        DcActionShared::PartyStart const start = DcActionShared::StartPartyRun(
            member, entry ? entry->row.wing : std::string(), DcActionShared::kResumeStartSource);
        Player* const owner = start.started ? OwnerOf(asker) : nullptr;
        if (!owner)
        {
            LOG_WARN("playerbots.dungeonclear", "Dungeon run of asker {}: the resume's start {}", asker, start.text);
            return false;
        }

        PlayerbotAI* const ownerAI = GET_PLAYERBOT_AI(owner);
        AiObjectContext* const context = ownerAI->GetAiObjectContext();
        DcStopRules::DropRedo(progress, DcRunStop::RedoKeys(context, record.map));
        DcRunStop::PutPlaces(context, progress);
        DcRunState& run = DcRecord::Driven(ownerAI);
        run.wipeCount.point = progress.wipePoint;
        run.wipeCount.wipes = progress.wipes;
        run.raidTries = progress.raidTries;
        run.startMs = DcStopRules::StartStamp(getMSTime(), progress.elapsedSeconds);
        GroupPurposeMgr::Instance().NoteRunResumed(asker, progress.elapsedSeconds);
        LOG_INFO("playerbots.dungeonclear",
                 "[DC:{}] the run of asker {} goes on after the stop: {} passed, {} skipped, {} bosses seen, {} s run, "
                 "{} wipes, {} bosses tried ({})",
                 owner->GetName(), asker, progress.passed.size(), progress.skipped.size(), progress.seenBosses.size(),
                 progress.elapsedSeconds, progress.wipes, progress.raidTries.size(), start.text);
        return true;
    }

    // The members inside walk out, as a run's end hands them the way (DcActionShared::BeginLeaving, once per instance
    // a member stands in). Called for `end abandoned <reason>` and for a stored `leaving` row, with no run going.
    void Release(uint32 asker)
    {
        Group* const group = GroupOf(asker);
        if (!group)
            return;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
            // A dead member gets no way out; asking for it would choose the party's door again
            if (!memberAI || !member->IsInWorld() || !member->IsAlive() || !member->GetMap() ||
                !member->GetMap()->IsDungeon())
                continue;
            // The leave trigger lives in the run's strategies: a member that logged in inside may not have them yet
            DcStrategyGate::Reconcile(member);
            if (!DcRun::Own(memberAI).exit)
                DcActionShared::BeginLeaving(member);
        }
    }

    // PvE development WPE40: the purpose of a raid ended (its evening over, too few members left, never all in): the
    // run ends with it, and the members inside walk out. The purpose holds its own end, so it ignores this run end.
    void Stop(uint32 asker, char const* cause)
    {
        if (Player* const owner = OwnerOf(asker))
            DcActionShared::DisableDungeonClear(GET_PLAYERBOT_AI(owner), "The raid's evening is over.",
                                                DcRunRowRules::End::Abandoned, cause);
        Release(asker);
    }
}  // namespace

bool DcRunStop::Held(Player* leader, DcRunState const& run)
{
    return DcPartyRunRules::Held(run.held, DcPartyState::WaitsByOrder(leader, leader));
}

bool DcRunStop::HoldLifted(Player* leader, DcRunState const& run)
{
    return DcPartyRunRules::GoesOn(run.enabled, run.paused, Held(leader, run), run.pauseReason == HOLD_REASON);
}

bool DcRunStop::SetHeld(uint32 asker, bool held, bool tellsPerson)
{
    Player* const owner = OwnerOf(asker);
    if (!owner)
        return false;

    DcRunState& run = DcRecord::Driven(GET_PLAYERBOT_AI(owner));
    run.held = held;
    if (!tellsPerson || !run.paused || run.pausedDoor.IsEmpty() || run.needSaid)
        return false;

    run.needSaid = true;
    return true;
}

void DcRunStop::EndForPerson(uint32 asker, bool done)
{
    Player* const owner = OwnerOf(asker);
    if (!owner)
        return;

    PlayerbotAI* const ownerAI = GET_PLAYERBOT_AI(owner);
    DcWipeRecovery const way = DcRun::Own(ownerAI).wipe;
    if (done)
        DcActionShared::DisableDungeonClear(ownerAI, DcActionShared::kReasonAllCleared, DcRunRowRules::End::Done);
    else
        DcActionShared::DisableDungeonClear(ownerAI, "You asked to leave \xe2\x80\x94 dungeon clear ended.",
                                            DcRunRowRules::End::Abandoned, DcRunRowRules::kCausePerson);
    // A driver that runs back as a ghost goes on, as the members do: it rises inside and comes out with them
    if (way.active)
        DcRun::Own(ownerAI).wipe = way;
}

void DcRunStop::WalkOut(uint32 asker, uint32 map, std::unordered_set<uint32>& handed)
{
    Group* const group = GroupOf(asker);
    if (!group || !map)
        return;

    uint32 door = 0;
    std::vector<Player*> late;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* const member = ref->GetSource();
        PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
        if (!memberAI || DcPlayerbotCompat::IsSelfBot(member) || !member->IsInWorld() || member->IsBeingTeleported() ||
            member->GetMapId() != map)
            continue;
        if (DcExitWalk const* const exit = DcRun::Own(memberAI).exit.get())
            door = exit->runDoor;
        if (member->IsAlive() && !handed.count(member->GetGUID().GetCounter()))
            late.push_back(member);
    }
    // The leave trigger lives in the run's strategies: a member that logged in inside may not have them yet
    for (Player* const member : late)
        DcStrategyGate::Reconcile(member);
    bool const first = handed.empty();
    // One call hands the way to every member on the map; another is due only for a member of another instance
    for (Player* const member : late)
        if (!handed.count(member->GetGUID().GetCounter()))
            DcActionShared::BeginLeaving(member, door, first, &handed);
}

std::string DcRunStop::SequenceOf(Player* owner, PlayerbotAI* ownerAI, DcRunState const& run, bool withMembers)
{
    if (!owner || !ownerAI)
        return std::string();
    AiObjectContext* const context = ownerAI->GetAiObjectContext();

    if (run.wipeHold.active)
        return "wipe";
    if (withMembers)
        if (Group* const group = owner->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* const member = ref->GetSource())
                    if (PlayerbotAI* const memberAI = GET_PLAYERBOT_AI(member);
                        memberAI && DcRun::Own(memberAI).wipe.active)
                        return "wipe";
    if (DcRezRecovery::IsPending(owner))
        return "rez";

    if (DungeonEventExecutor::IsPersistentAnchoredEventActive(context))
    {
        std::optional<DungeonBossInfo> const next =
            context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Get();
        return "event " + std::to_string(next ? next->eventId : 0);
    }

    // A conditional event between its steps: begun in this instance, not finished, not latched, still due
    Map* const map = owner->GetMap();
    DungeonEventProgress const& prog = context->GetValue<DungeonEventProgress&>(DcKey::ConditionalEventProgress)->Get();
    if (!map || !prog.eventId || prog.stepIndex == 0 || prog.instanceId != map->GetInstanceId())
        return std::string();
    DungeonEvent const* const ev = DungeonEventRegistry::Find(map->GetId(), prog.eventId);
    if (!ev || ev->activation != EventActivation::Conditional || prog.stepIndex >= ev->steps.size())
        return std::string();
    if (context->GetValue<std::unordered_set<uint32>&>(DcKey::ClearedAnchors)
            ->Get()
            .count(DungeonEventExecutor::ConditionalLatchKey(ev->id)))
        return std::string();
    if (!ev->condition || !ev->condition(owner, context))
        return std::string();
    return "conditional " + std::to_string(ev->id);
}

DcStopRules::Progress DcRunStop::NoteOf(AiObjectContext* context, DcRunState const& run)
{
    auto const values = [context](char const* key)
    {
        std::unordered_set<uint32> const& set = context->GetValue<std::unordered_set<uint32>&>(key)->Get();
        return std::vector<uint32>(set.begin(), set.end());
    };
    DcStopRules::Progress progress;
    progress.passed = values(DcKey::ClearedAnchors);
    progress.skipped = values(DcKey::Skipped);
    progress.seenBosses = values(DcKey::SeenBosses);
    progress.seenDueEvents = values(DcKey::SeenDueEvents);
    progress.stickyBoss = context->GetValue<uint32>(DcKey::StickyBoss)->Get();
    progress.wipePoint = run.wipeCount.point;
    progress.wipes = run.wipeCount.wipes;
    progress.raidTries = run.raidTries;
    progress.elapsedSeconds = run.startMs ? getMSTimeDiff(run.startMs, getMSTime()) / IN_MILLISECONDS : 0;
    return progress;
}

void DcRunStop::PutPlaces(AiObjectContext* context, DcStopRules::Progress const& progress)
{
    auto const put = [context](char const* key, std::vector<uint32> const& values)
    {
        context->GetValue<std::unordered_set<uint32>&>(key)->Get() =
            std::unordered_set<uint32>(values.begin(), values.end());
    };
    put(DcKey::ClearedAnchors, progress.passed);
    put(DcKey::Skipped, progress.skipped);
    put(DcKey::SeenBosses, progress.seenBosses);
    put(DcKey::SeenDueEvents, progress.seenDueEvents);
    context->GetValue<uint32>(DcKey::StickyBoss)->Set(progress.stickyBoss);
    // The last look at the next boss saw other sets
    context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Reset();
}

std::vector<uint32> DcRunStop::RedoKeys(AiObjectContext* context, uint32 mapId)
{
    std::vector<uint32> keys;
    if (!context)
        return keys;
    for (DungeonBossInfo const& info : context->GetValue<std::vector<DungeonBossInfo>>(DcKey::DungeonBosses)->Get())
        if (info.kind == DungeonAnchorKind::Objective && info.eventId)
            if (DungeonEvent const* const ev = DungeonEventRegistry::Find(mapId, info.eventId);
                ev && ev->redoAfterReload)
                keys.push_back(info.entry);
    for (DungeonEvent const* const ev : DungeonEventRegistry::Conditional(mapId))
        if (ev->redoAfterReload)
            keys.push_back(DungeonEventExecutor::ConditionalLatchKey(ev->id));
    return keys;
}

void DcRunStop::NoteFights()
{
    uint32 const now = getMSTime();
    for (ObjectGuid const& guid : DcStatusPublisher::ActiveTanks())
    {
        Player* const owner = ObjectAccessor::FindConnectedPlayer(guid);
        PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
        if (!ownerAI)
            continue;
        DcRunState& run = DcRecord::Driven(ownerAI);
        if (!run.enabled)
            continue;
        uint32 const runMap = run.runMap ? run.runMap : owner->GetMapId();

        // The party on the run's map: in combat, and the creature it fights (a boss first)
        bool inCombat = false;
        Player* inside = nullptr;
        uint32 victimEntry = 0;
        bool victimBoss = false;
        uint32 bossLeftPct = DcWipeRules::kUntouchedPct;
        Group* const group = owner->GetGroup();
        for (GroupReference* ref = group ? group->GetFirstMember() : nullptr; ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (!member || !member->IsInWorld() || member->GetMapId() != runMap)
                continue;
            inside = member;
            if (!member->IsInCombat())
                continue;
            inCombat = true;
            Creature* const victim = member->GetVictim() ? member->GetVictim()->ToCreature() : nullptr;
            if (victim && !victimBoss && (victim->IsDungeonBoss() || !victimEntry))
            {
                victimEntry = victim->GetEntry();
                victimBoss = victim->IsDungeonBoss();
            }
            if (victim && victim->IsDungeonBoss())
                bossLeftPct = std::min(bossLeftPct, static_cast<uint32>(victim->GetHealthPct()));
        }
        if (!group && owner->IsInCombat())
            inCombat = true;
        // With the driver outside, a tank that fights stands by here: its recovery's action, which else says so, runs
        // out of combat only (CN.111)
        if (inCombat && inside && owner->GetMapId() != runMap)
            if (Player* const tank = DcLeaderSignal::FindLeaderTank(inside); tank && tank != owner && tank->IsAlive())
                DcRecord::IsPassedOn(tank, true);

        DcRunRowRules::FightRow row;
        bool const wasFighting = run.fight.sinceMs != 0;
        if (DcRunRowRules::ObserveFight(run.fight, now, inCombat, victimEntry, victimBoss, row))
            EventLog::DungeonRun(owner, runMap, row.word, row.entry, row.seconds);
        // Kept after the fight, for the raid's wipe that is judged once it is over
        if (!wasFighting && run.fight.sinceMs)
            run.bossLeftPct = DcWipeRules::kUntouchedPct;
        run.bossLeftPct = std::min(run.bossLeftPct, bossLeftPct);
        DcRecord::NoteDriven(ownerAI);

        // The `section` row (dungeons WD29): the first fight to start after a boss credit ended a section (the
        // next section's first pull; the boss's own fight, still running at the credit, starts nothing).
        if (uint32 const passed = DcSectionRules::OnLook(run.section, !wasFighting && run.fight.sinceMs != 0))
            EventLog::DungeonRun(owner, runMap, "section", passed);
    }
}

namespace
{
    // The group manager's run start (GroupPurposeMgr::StartRuns), once a second on the world thread. A dungeon or raid
    // purpose whose members all stand in one instance of it starts its run from the purpose (kPurposeStartSource) with
    // the wing of its catalogue target; the purpose's step is the cue and the latch (ALL_IN_STEP, then RUN_STEP). A
    // party with a person (groups-3 GC14) starts at that person's word or own step (DungeonCompanyRules::MayStart),
    // and its running run rests while the person holds it or goes first (GC15). Once the run is done or given up,
    // what is left of it ends, and when the party leaves the bots inside get their way out (GC18;
    // DungeonCompanyRules::AtEnd says when).
    std::unordered_set<uint32> g_holds;  // askers whose run a person's hold rests
    std::unordered_map<uint32, std::unordered_set<uint32>> g_leaving;  // by asker: the members with a way out

    bool IsRunBot(Player const* player)
    {
        Player* const member = const_cast<Player*>(player);
        return GET_PLAYERBOT_AI(member) && !DcPlayerbotCompat::IsSelfBot(member);
    }

    // What is kept for a purpose that ended goes; a run left held would stay paused
    void Sweep(GroupPurposeMgr::View const* view)
    {
        for (auto it = g_holds.begin(); it != g_holds.end();)
        {
            bool const lives = view && std::any_of(view->byGroup.begin(), view->byGroup.end(),
                                                   [asker = *it](auto const& entry)
                                                   {
                                                       return entry.second.asker == asker &&
                                                              GroupPurposeRules::EntersInstance(entry.second.kind);
                                                   });
            if (lives)
            {
                ++it;
                continue;
            }
            DcRunStop::SetHeld(*it, false, false);
            it = g_holds.erase(it);
        }
        std::erase_if(g_leaving, [view](auto const& party) { return !view || !view->byAsker.count(party.first); });
    }

    // A Ready dungeon or raid party. True: its start is due
    bool Control(uint32 groupId, GroupPurposeMgr::ViewEntry const& purpose)
    {
        DungeonCompanyRules::Facts const& run = purpose.run;
        if (purpose.withPerson && (run.done || run.ends))
        {
            g_holds.erase(purpose.asker);
            DcRunStop::EndForPerson(purpose.asker, run.done);
            if (run.ends)
                DcRunStop::WalkOut(purpose.asker, GroupPurposeMgr::DungeonMapOf(purpose), g_leaving[purpose.asker]);
            return false;
        }
        DcPartyRunRules::Party party;
        party.allIn = purpose.step == GroupPurposeRules::ALL_IN_STEP;
        party.started = purpose.step == GroupPurposeRules::RUN_STEP;
        party.withPerson = purpose.withPerson;
        party.mayStart = run.mayStart;
        party.held = run.held;
        // A person that goes first and logged out still does: its party waits
        if (purpose.withPerson && run.first)
        {
            Player const* const first =
                ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(run.first));
            party.personFirst = !first || !IsRunBot(first);
        }
        DcPartyRunRules::Step const step = DcPartyRunRules::StepOf(party);
        if (step == DcPartyRunRules::Step::Hold)
            g_holds.insert(purpose.asker);
        else if (party.started)
            g_holds.erase(purpose.asker);
        if (party.started && DcRunStop::SetHeld(purpose.asker, step == DcPartyRunRules::Step::Hold,
                                                purpose.withPerson && !party.personFirst))
            GroupPurposeMgr::Instance().SayNeedsYou(groupId);
        return step == DcPartyRunRules::Step::Start;
    }

    DungeonRunMgr::StartAnswer Start(Player* member, std::string const& wing)
    {
        DcActionShared::PartyStart const result =
            DcActionShared::StartPartyRun(member, wing, DcActionShared::kPurposeStartSource);
        return {result.started, result.word, result.text};
    }
}

void DcRunStop::Register()
{
    DungeonRunMgr::DriverHooks hooks;
    hooks.facts = &Facts;
    hooks.hold = &Hold;
    hooks.unhold = &Unhold;
    hooks.exportProgress = &ExportProgress;
    hooks.resume = &Resume;
    hooks.release = &Release;
    hooks.stop = &Stop;
    hooks.version = DcStopRules::VERSION;
    hooks.sweep = &Sweep;
    hooks.control = &Control;
    hooks.start = &Start;
    DungeonRunMgr::Instance().RegisterDriver(hooks);
}
