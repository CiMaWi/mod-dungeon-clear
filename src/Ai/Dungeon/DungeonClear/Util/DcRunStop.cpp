/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcRunStop.h"

#include <optional>
#include <unordered_set>

#include "DungeonRunMgr.h"
#include "Group.h"
#include "GroupMgr.h"
#include "GroupPurposeMgr.h"
#include "Log.h"
#include "Map.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "Timer.h"

#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonEventRegistry.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcStopRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.h"

namespace
{
    Group* GroupOf(uint32 asker)
    {
        GroupPurposeRules::Purpose const* const purpose = GroupPurposeMgr::Instance().ByAsker(asker);
        return purpose && purpose->group ? sGroupMgr->GetGroupByGUID(purpose->group) : nullptr;
    }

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
            if (memberAI && DcRun::Of(memberAI).enabled)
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
        facts.sequenceName = DcRunStop::SequenceOf(owner, ownerAI, true);
        facts.sequence = !facts.sequenceName.empty();
        DcRunState const& run = DcRun::Of(ownerAI);
        facts.boundaryHolds =
            DungeonEventRegistry::StopBoundaryHolds(RunMapOf(owner, run.runMap ? run.runMap : owner->GetMapId()));
        return facts;
    }

    void Hold(uint32 asker)
    {
        Player* const owner = OwnerOf(asker);
        if (!owner)
            return;
        DcRun::Of(GET_PLAYERBOT_AI(owner)).drain = true;
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] the server is stopping: the run of asker {} holds",
                 owner->GetName(), asker);
    }

    void Unhold(uint32 asker)
    {
        Player* const owner = OwnerOf(asker);
        if (!owner)
            return;
        DcRunState& run = DcRun::Of(GET_PLAYERBOT_AI(owner));
        run.drain = false;
        // Only the drain's own pause is lifted: a wipe's hold or a door's pause keeps its own exit
        if (run.paused && run.pauseReason == DcRunStop::DRAIN_REASON)
            run.OnResume();
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] the stop was called off: the run of asker {} goes on",
                 owner->GetName(), asker);
    }

    std::vector<uint32> Values(std::unordered_set<uint32> const& set)
    {
        return std::vector<uint32>(set.begin(), set.end());
    }

    std::string ExportProgress(uint32 asker)
    {
        Player* const owner = OwnerOf(asker);
        if (!owner)
            return std::string();  // unreadable: the resume refuses it and the run ends `version`
        PlayerbotAI* const ownerAI = GET_PLAYERBOT_AI(owner);
        AiObjectContext* const context = ownerAI->GetAiObjectContext();
        DcRunState const& run = DcRun::Of(ownerAI);

        DcStopRules::Progress progress;
        progress.passed = Values(context->GetValue<std::unordered_set<uint32>&>(DcKey::ClearedAnchors)->Get());
        progress.skipped = Values(context->GetValue<std::unordered_set<uint32>&>(DcKey::Skipped)->Get());
        progress.seenBosses = Values(context->GetValue<std::unordered_set<uint32>&>(DcKey::SeenBosses)->Get());
        progress.seenDueEvents = Values(context->GetValue<std::unordered_set<uint32>&>(DcKey::SeenDueEvents)->Get());
        progress.stickyBoss = context->GetValue<uint32>(DcKey::StickyBoss)->Get();
        progress.wipePoint = run.wipeCount.point;
        progress.wipes = run.wipeCount.wipes;
        progress.elapsedSeconds = run.startMs ? getMSTimeDiff(run.startMs, getMSTime()) / IN_MILLISECONDS : 0;
        return DcStopRules::Export(progress);
    }

    // WD9d-ii: the start as StartPartyRun does it, the carried progress, the redo drop. Until then every restored run
    // is refused, and the coordinator ends it `version` and walks its members out.
    bool Resume(uint32 /*asker*/, DungeonRunRules::Record const& /*record*/) { return false; }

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
            if (!memberAI || !member->IsInWorld() || !member->GetMap() || !member->GetMap()->IsDungeon() ||
                DcRun::Of(memberAI).exit)
                continue;
            DcActionShared::BeginLeaving(member);
        }
    }
}  // namespace

std::string DcRunStop::SequenceOf(Player* owner, PlayerbotAI* ownerAI, bool withMembers)
{
    if (!owner || !ownerAI)
        return std::string();
    AiObjectContext* const context = ownerAI->GetAiObjectContext();
    DcRunState const& run = DcRun::Of(context);

    if (run.wipeHold.active)
        return "wipe";
    if (withMembers)
        if (Group* const group = owner->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* const member = ref->GetSource())
                    if (PlayerbotAI* const memberAI = GET_PLAYERBOT_AI(member);
                        memberAI && DcRun::Of(memberAI).wipe.active)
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

void DcRunStop::Register()
{
    DungeonRunMgr::DriverHooks hooks;
    hooks.facts = &Facts;
    hooks.hold = &Hold;
    hooks.unhold = &Unhold;
    hooks.exportProgress = &ExportProgress;
    hooks.resume = &Resume;
    hooks.release = &Release;
    hooks.version = DcStopRules::VERSION;
    DungeonRunMgr::Instance().RegisterDriver(hooks);
}
