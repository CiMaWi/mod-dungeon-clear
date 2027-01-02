/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcSectionStart.h"

#include <algorithm>
#include <cmath>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/Data/BossSpawnIndex.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonEventRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonWingRegistry.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Overrides/BossRosterRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcDifficulty.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunWing.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSectionPoints.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSectionStartRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.h"
#include "AiObjectContext.h"
#include "Creature.h"
#include "DungeonCatalog.h"
#include "EventLog.h"
#include "GameObject.h"
#include "Group.h"
#include "InstanceScript.h"
#include "Log.h"
#include "Map.h"
#include "MapMgr.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Pet.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "SpawnChances.h"
#include "Timer.h"

namespace
{
    constexpr float kArrivedYards = 10.0f;
    constexpr uint32 kArriveMaxMs = 10000;
    constexpr uint32 kInstantPasses = 5;  // sweeps in one go: a death can summon at once
    constexpr float kKillScan = 250.0f;   // a kill step's search without a radius (the executor's creature scan)
    constexpr float kFollowWalkMax = 200.0f;  // a performer's walk the drive follows by a teleport
    constexpr uint32 kStateEventIds = 64;     // `dc state` reads the map's events by id 1..this

    struct Pending
    {
        ObjectGuid bot;
        std::string botName;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        std::string wing;
        DcSectionRules::Model model;
        DcSectionStartRules::Plan plan;
        uint32 removed = 0;
        uint32 elapsedMs = 0;
        uint32 quietMs = 0;
        uint32 sinceSweepMs = 0;
        bool teleported = false;
        uint32 arriveMs = 0;
        // The drives (WD32): the plan's drives run, the cursor in the running one, its step's clock.
        uint32 drivesDone = 0;
        uint32 driveStep = 0;
        uint32 stepMs = 0;
        uint32 driveMs = 0;
        uint32 restarts = 0;
        uint32 stepsDriven = 0;
        bool driveStarted = false;
        bool stepPlaced = false;
    };

    // World thread only (the console and the world tick).
    std::vector<Pending> pending;

    // The place a creature belongs to: its spawn point, a summon's home.
    DcSectionRules::Pos PlaceOf(Creature const* creature)
    {
        if (ObjectGuid::LowType const spawnId = creature->GetSpawnId())
            if (CreatureData const* const data = sObjectMgr->GetCreatureData(spawnId))
                return {data->posX, data->posY, data->posZ};
        Position const& home = creature->GetHomePosition();
        return {home.GetPositionX(), home.GetPositionY(), home.GetPositionZ()};
    }

    // A creature a clear kills; an earlier boss is killed whatever this says.
    bool Killable(Creature const* creature, Player const* party)
    {
        if (creature->IsControlledByPlayer() || creature->IsPet() || creature->IsTotem() || creature->IsTrigger() ||
            creature->IsCritter() || creature->GetNpcFlags() != UNIT_NPC_FLAG_NONE)
            return false;
        if (creature->HasUnitFlag(UNIT_FLAG_NOT_SELECTABLE) || creature->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE) ||
            creature->IsImmuneToPC())
            return false;
        return !creature->IsFriendlyTo(party) && !party->IsFriendlyTo(creature);
    }

    bool Holds(std::vector<uint32> const& list, uint32 value)
    {
        return std::find(list.begin(), list.end(), value) != list.end();
    }

    // One pass over the instance's creatures (spawns and summons): every living one of an earlier section that a
    // clear kills dies. The victims are gathered first: a death can summon into the store.
    // While a drive runs (`leader` set), a summon unfriendly to the party within reach of the leader dies too
    // (DcSectionStartRules::DriveKills); the creatures a drive still needs are spared (Spared).
    uint32 SweepOnce(Map* map, Player const* party, DcSectionRules::Model const& model,
                     DcSectionStartRules::Plan const& plan, uint32 drivesDone, Player const* leader)
    {
        std::vector<Creature*> victims;
        for (auto const& entry : map->GetObjectsStore().GetElements()._elements._element)
        {
            Creature* const creature = entry.second;
            if (!creature || !creature->IsInWorld() || !creature->IsAlive())
                continue;
            if (DcSectionStartRules::Spared(plan, drivesDone, creature->GetEntry(), creature->IsInCombat()))
                continue;
            bool const killable = Killable(creature, party);
            if (leader &&
                DcSectionStartRules::DriveKills(creature->IsSummon(), killable, creature->GetExactDist(leader)))
            {
                victims.push_back(creature);
                continue;
            }
            if (!Holds(plan.bossEntries, creature->GetEntry()) && !Holds(plan.killEntries, creature->GetEntry()) &&
                !killable)
                continue;
            if (DcSectionStartRules::Before(model, plan.section, PlaceOf(creature)))
                victims.push_back(creature);
        }
        uint32 killed = 0;
        for (Creature* const creature : victims)
            if (creature->IsInWorld() && creature->IsAlive())
            {
                creature->KillSelf(false);
                ++killed;
            }
        return killed;
    }

    uint32 Sweep(Map* map, Player const* party, DcSectionRules::Model const& model,
                 DcSectionStartRules::Plan const& plan, uint32 drivesDone = 0, Player const* leader = nullptr)
    {
        uint32 killed = 0;
        for (uint32 pass = 0; pass < kInstantPasses; ++pass)
        {
            uint32 const now = SweepOnce(map, party, model, plan, drivesDone, leader);
            killed += now;
            if (!now)
                break;
        }
        return killed;
    }

    bool IsDriven(DcSectionStartRules::Plan const& plan, uint32 id)
    {
        for (DcSectionStartRules::Drive const& drive : plan.drives)
            if (drive.event == id)
                return true;
        return false;
    }

    // The doors the plan's events wait on, at their wanted state; the grids holding them loaded first. A driven
    // event's doors are its script's.
    uint32 SetDoors(Map* map, DcSectionStartRules::Plan const& plan)
    {
        std::vector<std::pair<uint32, uint32>> doors;  // GO entry, wanted state
        for (uint32 const id : plan.events)
            if (DungeonEvent const* const event = DungeonEventRegistry::Find(map->GetId(), id);
                event && !IsDriven(plan, id))
                for (EventStep const& step : event->steps)
                    if (step.kind == EventStepKind::WaitForGameObjectState && step.goEntry)
                        doors.emplace_back(step.goEntry, step.wantState);
        if (doors.empty())
            return 0;
        auto const wanted = [&doors](uint32 entry) -> std::optional<uint32>
        {
            for (auto const& door : doors)
                if (door.first == entry)
                    return door.second;
            return std::nullopt;
        };
        for (auto const& kv : sObjectMgr->GetAllGOData())
            if (kv.second.mapid == map->GetId() && wanted(kv.second.id))
                map->LoadGrid(kv.second.posX, kv.second.posY);
        uint32 set = 0;
        for (auto const& kv : map->GetGameObjectBySpawnIdStore())
            if (GameObject* const go = kv.second)
                if (std::optional<uint32> const state = wanted(go->GetEntry()))
                {
                    go->SetGoState(GOState(*state));
                    ++set;
                }
        return set;
    }

    // The earlier anchored events' object uses, made by `bot` as the event's UseGameObject step makes them: the
    // object nearest the step's place (else the last place before it), only while it is ready and the step's skip
    // data is unmet. The grids holding the objects are loaded first.
    uint32 UseObjects(Map* map, Player* bot, DcSectionStartRules::Plan const& plan)
    {
        InstanceScript const* const script = map->ToInstanceMap() ? map->ToInstanceMap()->GetInstanceScript() : nullptr;
        uint32 used = 0;
        for (uint32 const id : plan.useEvents)
        {
            DungeonEvent const* const event = DungeonEventRegistry::Find(map->GetId(), id);
            if (!event)
                continue;
            Position at;
            bool placed = false;
            for (EventStep const& step : event->steps)
            {
                bool const stepPlaced = step.x != 0.0f || step.y != 0.0f || step.z != 0.0f;
                if (stepPlaced)
                {
                    at.Relocate(step.x, step.y, step.z);
                    placed = true;
                }
                if (step.kind != EventStepKind::UseGameObject || !step.goEntry)
                    continue;
                if (step.skipIfDataId >= 0 && script &&
                    script->GetData(static_cast<uint32>(step.skipIfDataId)) == step.skipIfDataValue)
                    continue;
                for (auto const& kv : sObjectMgr->GetAllGOData())
                    if (kv.second.mapid == map->GetId() && kv.second.id == step.goEntry)
                        map->LoadGrid(kv.second.posX, kv.second.posY);
                GameObject* nearest = nullptr;
                for (auto const& kv : map->GetGameObjectBySpawnIdStore())
                    if (GameObject* const go = kv.second; go && go->GetEntry() == step.goEntry)
                        if (!nearest || (placed && go->GetExactDist(&at) < nearest->GetExactDist(&at)))
                            nearest = go;
                if (nearest && nearest->GetGoState() == GO_STATE_READY)
                {
                    nearest->Use(bot);
                    ++used;
                }
            }
        }
        return used;
    }

    // The grids of the map's spawns that lie before the section, so their creatures exist to die.
    void LoadEarlierGrids(Map* map, DcSectionRules::Model const& model, uint32 section)
    {
        for (auto const& kv : sObjectMgr->GetAllCreatureData())
        {
            CreatureData const& data = kv.second;
            if (data.mapid == map->GetId() &&
                DcSectionStartRules::Before(model, section, {data.posX, data.posY, data.posZ}))
                map->LoadGrid(data.posX, data.posY);
        }
    }

    std::vector<Player*> MembersIn(Player* bot)
    {
        std::vector<Player*> members;
        if (Group* const group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* const member = ref->GetSource())
                    members.push_back(member);
        return members;
    }

    // The run starts as `dc start` starts it; then what lay before the section is marked passed in it.
    void Finish(Pending const& p, Player* bot)
    {
        DcActionShared::PartyStart const start = DcActionShared::StartPartyRun(bot, p.wing);
        Player* const owner = start.started ? DcLeaderSignal::FindRunOwner(bot) : nullptr;
        PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
        if (!ownerAI)
        {
            LOG_WARN("playerbots.dungeonclear", "DCSECTIONSTART {}: section {} not started: {}", p.botName,
                     p.plan.section, start.text);
            return;
        }
        AiObjectContext* const context = ownerAI->GetAiObjectContext();
        std::unordered_set<uint32>& cleared =
            context->GetValue<std::unordered_set<uint32>&>(DcKey::ClearedAnchors)->Get();
        for (uint32 const entry : p.plan.latches)
            cleared.insert(entry);
        for (uint32 const id : p.plan.conditionalDone)
            cleared.insert(DungeonEventExecutor::ConditionalLatchKey(id));
        // The start's own look at the next boss saw no marks: look again.
        context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Reset();
        LOG_INFO("playerbots.dungeonclear",
                 "DCSECTIONSTART {}: section {}/{} started after {} ms, {} creatures removed in all, {} entries and {} "
                 "conditional events marked passed, {} events driven in {} steps; {}",
                 p.botName, p.plan.section, p.plan.count, p.elapsedMs, p.removed, p.plan.latches.size(),
                 p.plan.conditionalDone.size(), p.plan.drives.size(), p.stepsDriven, start.text);
    }

    // A bot's fight ends with its move: a live target left in the combat engine after a same-map teleport keeps the
    // party waiting on a hunt that the section has no use for. Same pattern as the purge (DcCombatPurge): the attack,
    // the selection and the bot's value together, and the pet with its owner. A person's target is never ours to clear.
    void DropFight(Player* member)
    {
        PlayerbotAI* const memberAI = GET_PLAYERBOT_AI(member);
        if (!memberAI)
            return;
        member->CombatStopWithPets(true);
        member->AttackStop();
        member->SetTarget();
        if (AiObjectContext* const ctx = memberAI->GetAiObjectContext())
            ctx->GetValue<Unit*>(DcKey::Stock::CurrentTarget)->Set(nullptr);
        if (Pet* const pet = member->GetPet())
        {
            pet->AttackStop();
            pet->SetTarget();
        }
    }

    void TeleportParty(Player* bot, Map* map, float x, float y, float z)
    {
        for (Player* const member : MembersIn(bot))
            if (member->GetMap() == map && member->IsAlive())
            {
                DropFight(member);
                member->TeleportTo(map->GetId(), x, y, z, member->GetOrientation());
            }
    }

    // The place the run starts an anchored event: its anchor's; none for a conditional event.
    bool AnchorOf(DcSectionRules::Model const& model, uint32 eventId, Position& at)
    {
        for (DcSectionRules::Section const& section : model.sections)
            for (DcSectionRules::Point const& anchor : section.anchors)
                if (anchor.eventId == eventId)
                {
                    at.Relocate(anchor.x, anchor.y, anchor.z);
                    return true;
                }
        return false;
    }

    enum class DriveTick : uint8
    {
        Running,
        Done,
        Failed,
    };

    void NextDriveStep(Pending& p, DungeonEventProgress& prog)
    {
        ++p.driveStep;
        ++p.stepsDriven;
        p.stepMs = 0;
        p.stepPlaced = false;
        prog.stepStartMs = getMSTime();
        prog.attempts = 0;
    }

    // One tick of the running drive (DcSectionStartRules::DriveFor): the event's steps in order with the leader,
    // through the run's own step performer; the party teleported where the run walks; a named kill by the leader's
    // hand; a clear around its place. `why` names a failure.
    DriveTick Drive(Pending& p, Player* bot, Map* map, Player* leader, uint32 diff, std::string& why)
    {
        DcSectionStartRules::Drive const& drive = p.plan.drives[p.drivesDone];
        DungeonEvent const* const event = DungeonEventRegistry::Find(map->GetId(), drive.event);
        PlayerbotAI* const ai = GET_PLAYERBOT_AI(leader);
        if (!event || !ai)
        {
            why = !event ? "the event is not in the registry" : "the leader is no bot";
            return DriveTick::Failed;
        }
        AiObjectContext* const context = ai->GetAiObjectContext();
        // The run's own progress value: hooks read its step clock.
        DungeonEventProgress& prog = context->GetValue<DungeonEventProgress&>(DcKey::EventProgress)->Get();
        uint32 const now = getMSTime();
        if (!p.driveStarted)
        {
            // A conditional event whose predicate is not due has nothing left to do (its own trigger says so).
            if (event->activation == EventActivation::Conditional && event->condition &&
                !event->condition(leader, context))
                return DriveTick::Done;
            p.driveStarted = true;
            p.driveStep = 0;
            p.stepMs = 0;
            p.driveMs = 0;
            p.restarts = 0;
            p.stepPlaced = false;
            prog = DungeonEventProgress{};
            prog.eventId = event->id;
            prog.instanceId = map->GetInstanceId();
            prog.stepStartMs = now;
            prog.lastDriveMs = now;
            prog.progressMs = now;
            Position anchor;
            if (event->activation == EventActivation::Anchored && AnchorOf(p.model, event->id, anchor))
            {
                TeleportParty(bot, map, anchor.GetPositionX(), anchor.GetPositionY(), anchor.GetPositionZ());
                p.stepPlaced = true;  // the first step waits for the arrival
                p.arriveMs = 0;
            }
            LOG_INFO("playerbots.dungeonclear", "DCSECTIONSTART {}: drive of event {} '{}' begins ({} steps)",
                     p.botName, event->id, event->name, drive.steps.size());
            return DriveTick::Running;
        }
        p.driveMs += diff;
        if (p.stepPlaced && p.driveStep == 0 && p.stepMs == 0 && p.arriveMs < kArriveMaxMs)
        {
            // Arriving at the anchor.
            p.arriveMs += diff;
            Position anchor;
            if (AnchorOf(p.model, event->id, anchor) && leader->GetExactDist(&anchor) > kArrivedYards)
                return DriveTick::Running;
            p.arriveMs = kArriveMaxMs;
        }
        if (p.driveStep == 0 && p.stepMs == 0)
            p.stepPlaced = false;
        if (event->completeGoEntry)
            if (GameObject const* const go = leader->FindNearestGameObject(
                    event->completeGoEntry, event->completeGoRadius > 0.0f ? event->completeGoRadius : 100.0f);
                go && static_cast<uint32>(go->GetGoState()) == event->completeGoState)
                return DriveTick::Done;
        if (p.driveStep >= drive.steps.size())
            return DriveTick::Done;

        DcSectionStartRules::DriveStep const& at = drive.steps[p.driveStep];
        EventStep const& step = event->steps[at.step];
        p.stepMs += diff;
        if (DcSectionStartRules::DriveStepTimedOut(p.stepMs, step.timeoutMs))
        {
            why = "step " + std::to_string(at.step) + " timed out";
            return DriveTick::Failed;
        }
        switch (at.action)
        {
            case DcSectionStartRules::DriveAction::Teleport:
            {
                if (!p.stepPlaced)
                {
                    TeleportParty(bot, map, step.x, step.y, step.z);
                    p.stepPlaced = true;
                    return DriveTick::Running;
                }
                float const radius = std::max(step.radius, kArrivedYards);
                if (leader->GetExactDist(step.x, step.y, step.z) > radius && p.stepMs < kArriveMaxMs)
                    return DriveTick::Running;
                NextDriveStep(p, prog);
                return DriveTick::Running;
            }
            case DcSectionStartRules::DriveAction::Kill:
            {
                float const search = step.radius > 0.0f ? step.radius : kKillScan;
                std::list<Creature*> found;
                leader->GetCreatureListWithEntryInGrid(found, at.entry, search);
                for (Creature* const creature : found)
                    if (creature->IsInWorld() && creature->IsAlive())
                    {
                        // The leader's damage, all of it: the kill is the party's, so the corpse carries its loot
                        // (Unit::Kill alone leaves the player-damage share unmet, and the core then drops the loot).
                        Unit::DealDamage(leader, creature, creature->GetHealth(), nullptr, DIRECT_DAMAGE,
                                         SPELL_SCHOOL_MASK_NORMAL, nullptr, false);
                        LOG_INFO("playerbots.dungeonclear", "DCSECTIONSTART {}: event {} step {}: {} killed by {}",
                                 p.botName, event->id, at.step, creature->GetName(), leader->GetName());
                    }
                prog.stepIndex = at.step;
                if (DungeonEventExecutor::RunStep(leader, context, step, prog, now) == StepResult::Done)
                    NextDriveStep(p, prog);
                return DriveTick::Running;
            }
            case DcSectionStartRules::DriveAction::Clear:
            {
                if (!p.stepPlaced)
                {
                    TeleportParty(bot, map, step.x, step.y, step.z);
                    p.stepPlaced = true;
                }
                float const radius = step.radius > 0.0f ? step.radius : 50.0f;
                std::vector<Creature*> victims;
                for (auto const& entry : map->GetObjectsStore().GetElements()._elements._element)
                {
                    Creature* const creature = entry.second;
                    if (!creature || !creature->IsInWorld() || !creature->IsAlive() || !Killable(creature, leader))
                        continue;
                    if (creature->GetExactDist2d(step.x, step.y) > radius ||
                        (step.zBand > 0.0f && std::fabs(creature->GetPositionZ() - step.z) > step.zBand))
                        continue;
                    victims.push_back(creature);
                }
                for (Creature* const creature : victims)
                    if (creature->IsInWorld() && creature->IsAlive())
                        creature->KillSelf(false);
                if (victims.empty())
                    NextDriveStep(p, prog);
                return DriveTick::Running;
            }
            case DcSectionStartRules::DriveAction::Perform:
            {
                prog.stepIndex = at.step;
                StepResult const result = DungeonEventExecutor::RunStep(leader, context, step, prog, now);
                if (prog.stepIndex != at.step)
                {
                    // The script asked for a restart: the drive begins the event again, as the executor does.
                    if (++p.restarts > DcSectionStartRules::kDriveRestartsMax)
                    {
                        why = "step " + std::to_string(at.step) + " restarted the event more than " +
                              std::to_string(DcSectionStartRules::kDriveRestartsMax) + " times";
                        return DriveTick::Failed;
                    }
                    LOG_INFO("playerbots.dungeonclear", "DCSECTIONSTART {}: event {} step {} restarts the event",
                             p.botName, event->id, at.step);
                    p.driveStep = 0;
                    p.stepMs = 0;
                    p.stepPlaced = false;
                    return DriveTick::Running;
                }
                if (result == StepResult::Done)
                {
                    NextDriveStep(p, prog);
                    return DriveTick::Running;
                }
                if (result == StepResult::Blocked || result == StepResult::Failed)
                {
                    why = "step " + std::to_string(at.step) + " reports it cannot finish";
                    return DriveTick::Failed;
                }
                // The performer walks the leader (to a talker, an object, a hold's spot): the drive teleports it
                // there, as it teleports the party where the run walks.
                float x = 0.0f;
                float y = 0.0f;
                float z = 0.0f;
                if (leader->GetMotionMaster()->GetCurrentMovementGeneratorType() == POINT_MOTION_TYPE &&
                    leader->GetMotionMaster()->GetDestination(x, y, z) &&
                    leader->GetExactDist(x, y, z) <= kFollowWalkMax)
                {
                    leader->StopMoving();
                    leader->NearTeleportTo(x, y, z, leader->GetOrientation());
                }
                return DriveTick::Running;
            }
        }
        return DriveTick::Running;
    }

    // One pending fixture's tick; false when it is done or dropped.
    bool Step(Pending& p, uint32 diff)
    {
        Player* const bot = ObjectAccessor::FindPlayer(p.bot);
        Map* const map = sMapMgr->FindMap(p.mapId, p.instanceId);
        if (!bot || !bot->IsInWorld() || !map || bot->GetMap() != map)
        {
            LOG_WARN("playerbots.dungeonclear", "DCSECTIONSTART {}: section {} dropped: the bot left its instance",
                     p.botName, p.plan.section);
            return false;
        }
        p.elapsedMs += diff;
        if (!p.teleported)
        {
            p.quietMs += diff;
            p.sinceSweepMs += diff;
            bool const driving = p.drivesDone < p.plan.drives.size();
            Player* const leader = driving ? DcLeaderSignal::FindLeaderTank(bot) : nullptr;
            Player* const driver = leader ? leader : bot;
            if (p.sinceSweepMs >= DcSectionStartRules::kSweepEveryMs)
            {
                p.sinceSweepMs = 0;
                if (uint32 const killed = Sweep(map, bot, p.model, p.plan, p.drivesDone, driving ? driver : nullptr))
                {
                    p.removed += killed;
                    p.quietMs = 0;
                    LOG_INFO("playerbots.dungeonclear", "DCSECTIONSTART {}: {} more creatures removed after {} ms",
                             p.botName, killed, p.elapsedMs);
                }
            }
            if (driving)
            {
                std::string why;
                DriveTick const tick = Drive(p, bot, map, driver, diff, why);
                uint32 const event = p.plan.drives[p.drivesDone].event;
                if (tick == DriveTick::Failed)
                {
                    uint32 const step = p.driveStep < p.plan.drives[p.drivesDone].steps.size()
                                            ? p.plan.drives[p.drivesDone].steps[p.driveStep].step
                                            : 0;
                    LOG_WARN("playerbots.dungeonclear",
                             "DCSECTIONSTART {}: section {} drive failed: event {} step {}: {}", p.botName,
                             p.plan.section, event, step, why);
                    EventLog::DungeonRun(driver, p.mapId, DcRunRowRules::kFixtureFailed, event, step);
                    return false;
                }
                if (tick == DriveTick::Done)
                {
                    LOG_INFO("playerbots.dungeonclear", "DCSECTIONSTART {}: drive of event {} done after {} ms",
                             p.botName, event, p.driveMs);
                    ++p.drivesDone;
                    p.driveStarted = false;
                    p.arriveMs = 0;
                    p.quietMs = 0;  // the settle starts after the last drive
                }
                return true;
            }
            if (!DcSectionStartRules::Settled(p.plan, p.elapsedMs, p.quietMs))
                return true;
            for (Player* const member : MembersIn(bot))
                if (member->GetMap() == map)
                    member->TeleportTo(p.mapId, p.plan.start.x, p.plan.start.y, p.plan.start.z,
                                       member->GetOrientation());
            p.teleported = true;
            return true;
        }
        p.arriveMs += diff;
        Player* const leader = DcLeaderSignal::FindLeaderTank(bot);
        bool const arrived = leader && leader->GetExactDist(p.plan.start.x, p.plan.start.y, p.plan.start.z) <=
                                           kArrivedYards;
        if (!arrived && p.arriveMs < kArriveMaxMs)
            return true;
        Finish(p, bot);
        return false;
    }
}

namespace DcSectionStart
{
    DcSectionRules::Model BotlessModel(uint32 mapId, std::string const& wing, bool haveArrival,
                                       DcSectionRules::Pos const& arrival, std::string& refusal)
    {
        std::vector<DungeonBossInfo> roster = BossRosterRegistry::Apply(
            mapId, DcDiffKey::Dungeon(0), BossSpawnIndex::Get(mapId, DUNGEON_DIFFICULTY_NORMAL));
        DungeonWingLayout const* const layout = DungeonWingRegistry::Get(mapId);
        if (!wing.empty() && layout && layout->isolated)
        {
            DungeonWing const* const found = DungeonWingRegistry::FindWing(*layout, wing);
            if (!found)
            {
                refusal = "no such wing";
                return {};
            }
            roster = DcRunWing::FilterToWing(roster, *found);
        }
        // The kill bits a credit can set on this map decide which bosses end a section with a `boss` row.
        std::vector<DcSectionRules::Point> const points = DcSectionPoints::Points(
            mapId, roster, sObjectMgr->GetDungeonEncounterList(mapId, DUNGEON_DIFFICULTY_NORMAL));
        std::vector<DcSectionRules::Hint> const hints =
            DcSectionPoints::Hints(mapId, DUNGEON_DIFFICULTY_NORMAL, roster);
        DcSectionRules::Pos from = arrival;
        if (!haveArrival)
            if (AreaTriggerTeleport const* const entrance = sObjectMgr->GetMapEntranceTrigger(mapId))
                from = {entrance->target_X, entrance->target_Y, entrance->target_Z};
        return DcSectionRules::Build(points, from, hints, DcSectionPoints::Starts(mapId));
    }

    std::vector<DcSectionStartRules::Event> Events(uint32 mapId, DcSectionRules::Model const& model)
    {
        using DcSectionStartRules::StepKind;
        auto const read = [](DungeonEvent const& event, bool conditional)
        {
            DcSectionStartRules::Event info;
            info.id = event.id;
            info.name = event.name;
            info.conditional = conditional;
            info.repeatable = event.repeatable;
            info.bossEntry = event.panelSortAfterBossEntry ? event.panelSortAfterBossEntry : event.panelGatesBossEntry;
            info.gatesBoss = !event.panelSortAfterBossEntry && event.panelGatesBossEntry;
            for (EventStep const& step : event.steps)
            {
                if (step.x != 0.0f || step.y != 0.0f || step.z != 0.0f)
                {
                    info.hasEnd = true;
                    info.end = {step.x, step.y, step.z};
                }
                DcSectionStartRules::Step kind;
                switch (step.kind)
                {
                    case EventStepKind::MoveTo:
                        // A garrison move holds until a scripted value, boss state or spawn: a sequence.
                        if (step.instanceDataId >= 0 || step.persistentDataId >= 0 || step.bossStateId >= 0 ||
                            step.creatureEntry)
                            kind.kind = StepKind::Hold;
                        break;
                    case EventStepKind::KillCreature:
                        kind = {StepKind::Kill, step.creatureEntry};
                        break;
                    case EventStepKind::ClearRadius:
                        kind.kind = StepKind::Kill;
                        break;
                    case EventStepKind::WaitForGameObjectState:
                        kind = {StepKind::Door, step.goEntry};
                        break;
                    case EventStepKind::UseGameObject:
                        kind = {StepKind::Use, step.goEntry};
                        break;
                    case EventStepKind::Gossip:
                        kind.kind = StepKind::Talk;
                        break;
                    case EventStepKind::CastSpell:
                    case EventStepKind::UseItem:
                    case EventStepKind::UseItemOnGO:
                    case EventStepKind::UseItemAt:
                        kind.kind = StepKind::Cast;
                        break;
                    case EventStepKind::EscortCreature:
                        kind = {StepKind::Escort, step.escortDoneEntry};
                        break;
                    case EventStepKind::WaitForSpawn:
                        kind.kind = StepKind::Spawn;
                        break;
                    case EventStepKind::Custom:
                        kind.kind = StepKind::Hook;
                        break;
                    default:  // jumps, drops, raw paths, teleports, waits, water breathing
                        break;
                }
                info.steps.push_back(kind);
            }
            return info;
        };
        std::vector<DcSectionStartRules::Event> events;
        for (DungeonEvent const* event : DungeonEventRegistry::Conditional(mapId, DcDiffKey::Dungeon(0)))
            if (event)
                events.push_back(read(*event, true));
        for (DcSectionRules::Section const& s : model.sections)
            for (DcSectionRules::Point const& anchor : s.anchors)
                if (anchor.eventId)
                    if (DungeonEvent const* const event = DungeonEventRegistry::Find(mapId, anchor.eventId))
                        events.push_back(read(*event, false));
        return events;
    }

    namespace
    {
        // Plans section `section` of `instance`: its model and its plan, or why it cannot be started directly.
        // Changes nothing.
        std::string Prepare(InstanceMap* instance, uint32 section, std::string const& wing,
                            std::optional<DcSectionRules::Pos> const& given, DcSectionRules::Model& model,
                            DcSectionStartRules::Plan& plan)
        {
            uint32 const mapId = instance->GetId();
            // The catalogue row of this map and wing, else any row of the map.
            std::optional<DcSectionRules::Pos> listed;
            if (std::shared_ptr<DungeonCatalog::Catalogue const> const catalogue = DungeonCatalog::Current())
                for (DungeonCatalog::Entry const& entry : catalogue->entries)
                {
                    if (entry.mapId != mapId || (listed && entry.row.wing != wing))
                        continue;
                    listed = DcSectionRules::Pos{entry.insideX, entry.insideY, entry.insideZ};
                    if (entry.row.wing == wing)
                        break;
                }
            std::optional<DcSectionRules::Pos> trigger;
            if (AreaTriggerTeleport const* const entrance = sObjectMgr->GetMapEntranceTrigger(mapId))
                trigger = DcSectionRules::Pos{entrance->target_X, entrance->target_Y, entrance->target_Z};
            std::optional<DcSectionRules::Pos> const arrival =
                DcSectionStartRules::ArrivalOf(given, listed, trigger);
            if (!arrival)
                return "nothing names the map's entrance";
            std::string refusal;
            model = BotlessModel(mapId, wing, true, *arrival, refusal);
            if (!refusal.empty())
                return refusal;

            plan = DcSectionStartRules::PlanFor(model, section, Events(mapId, model));
            if (!plan.refusal.empty())
                return plan.refusal;
            InstanceScript* const script = instance->GetInstanceScript();
            if (plan.creditMask && !script)
                return "the instance has no script to hold its kill bits";
            if (script && script->GetEncounterCount())
                for (uint32 const entry : plan.bossEntries)
                {
                    bool spawned = false;
                    for (auto const& kv : sObjectMgr->GetAllCreatureData())
                    {
                        if (kv.second.mapid != mapId)
                            continue;
                        std::vector<SpawnEntry> const entries = EntriesOfSpawn(kv.second);
                        spawned = std::any_of(entries.begin(), entries.end(),
                                              [entry](SpawnEntry const& one) { return one.entry == entry; });
                        if (spawned)
                            break;
                    }
                    if (!spawned)
                        return "boss " + std::to_string(entry) +
                               " before the section has no spawn (a script summons it) and the map's script keeps boss "
                               "states the fixture cannot set";
                }
            return "";
        }
    }

    std::string CannotStart(Player* bot, uint32 section, std::string const& wing,
                            std::optional<DcSectionRules::Pos> const& arrival)
    {
        InstanceMap* const instance = bot->GetMap() ? bot->GetMap()->ToInstanceMap() : nullptr;
        if (!instance)
            return "not in a dungeon instance";
        DcSectionRules::Model model;
        DcSectionStartRules::Plan plan;
        return Prepare(instance, section, wing, arrival, model, plan);
    }

    bool IsPending(ObjectGuid bot)
    {
        return std::any_of(pending.begin(), pending.end(), [bot](Pending const& p) { return p.bot == bot; });
    }

    std::string Begin(Player* bot, uint32 section, std::string const& wing,
                      std::optional<DcSectionRules::Pos> const& arrival)
    {
        Map* const map = bot->GetMap();
        InstanceMap* const instance = map ? map->ToInstanceMap() : nullptr;
        if (!instance || !map->IsDungeon())
            return "refused: not in a dungeon instance";
        std::vector<Player*> const members = MembersIn(bot);
        for (Player* const member : members)
        {
            if (!member->IsInWorld() || member->GetMap() != map)
                return "refused: " + member->GetName() + " is not in the instance";
            if (PlayerbotAI* const ai = GET_PLAYERBOT_AI(member); ai && DcRun::Of(ai).enabled)
                return "refused: a run is already going";
        }
        Group* const group = bot->GetGroup();
        for (Pending const& p : pending)
            if (Player* const other = ObjectAccessor::FindPlayer(p.bot); other && other->GetGroup() == group)
                return "refused: a section start is already pending for the party";

        DcSectionRules::Model model;
        DcSectionStartRules::Plan plan;
        if (std::string const refusal = Prepare(instance, section, wing, arrival, model, plan); !refusal.empty())
            return "refused: " + refusal;
        InstanceScript* const script = instance->GetInstanceScript();

        LoadEarlierGrids(map, model, section);
        uint32 removed = Sweep(map, bot, model, plan);
        uint32 const uses = UseObjects(map, bot, plan);
        if (uses)
            removed += Sweep(map, bot, model, plan);
        if (plan.creditMask)
            script->SetCompletedEncountersMask(script->GetCompletedEncounterMask() | plan.creditMask, true);
        uint32 const doors = SetDoors(map, plan);

        Pending p;
        p.bot = bot->GetGUID();
        p.botName = bot->GetName();
        p.mapId = map->GetId();
        p.instanceId = map->GetInstanceId();
        p.wing = wing;
        p.removed = removed;
        p.model = std::move(model);
        p.plan = plan;
        pending.push_back(std::move(p));

        std::string eventList;
        for (uint32 const id : plan.events)
            eventList += (eventList.empty() ? "" : ",") + std::to_string(id);
        std::string driveList;
        for (DcSectionStartRules::Drive const& drive : plan.drives)
            driveList += (driveList.empty() ? "" : ",") + std::to_string(drive.event);
        std::string const text =
            "section " + std::to_string(section) + "/" + std::to_string(plan.count) + ": " +
            std::to_string(DcSectionStartRules::Bits(plan.creditMask)) + " bosses credited, " +
            std::to_string(plan.events.size()) + " steps completed, " + std::to_string(removed) +
            " creatures removed; doors=" + std::to_string(doors) + " uses=" + std::to_string(uses) +
            " events=" + (eventList.empty() ? "-" : eventList) + " drives=" + (driveList.empty() ? "-" : driveList) +
            " map=" + std::to_string(map->GetId()) + " instance=" + std::to_string(map->GetInstanceId());
        LOG_INFO("playerbots.dungeonclear", "DCSECTIONSTART {}: {}", bot->GetName(), text);
        return "ok, " + text;
    }

    std::string State(Player* bot, std::string const& tag)
    {
        Map* const map = bot->GetMap();
        InstanceMap* const instance = map ? map->ToInstanceMap() : nullptr;
        InstanceScript* const script = instance ? instance->GetInstanceScript() : nullptr;
        if (!script)
            return "refused: not in an instance with a script";
        // What the map's events name: instance data ids, boss state ids, objects and creatures.
        std::set<uint32> dataIds;
        std::set<uint32> bossIds;
        std::set<uint32> goEntries;
        std::set<uint32> npcEntries;
        for (uint32 id = 1; id <= kStateEventIds; ++id)
            if (DungeonEvent const* const event = DungeonEventRegistry::Find(map->GetId(), id))
            {
                if (event->completeGoEntry)
                    goEntries.insert(event->completeGoEntry);
                for (EventStep const& step : event->steps)
                {
                    if (step.instanceDataId >= 0)
                        dataIds.insert(static_cast<uint32>(step.instanceDataId));
                    if (step.skipIfDataId >= 0)
                        dataIds.insert(static_cast<uint32>(step.skipIfDataId));
                    if (step.bossStateId >= 0)
                        bossIds.insert(static_cast<uint32>(step.bossStateId));
                    if (step.goEntry)
                        goEntries.insert(step.goEntry);
                    if (step.creatureEntry)
                        npcEntries.insert(step.creatureEntry);
                }
            }
        std::string data;
        for (uint32 const id : dataIds)
            data += (data.empty() ? "" : ",") + std::to_string(id) + ":" + std::to_string(script->GetData(id));
        std::string bosses;
        for (uint32 id = 0; id < script->GetEncounterCount(); ++id)
            bosses += (bosses.empty() ? "" : ",") + std::to_string(id) + ":" + std::to_string(script->GetBossState(id));
        std::map<std::string, uint32> objects;  // entry:spawnId -> state
        for (auto const& kv : map->GetGameObjectBySpawnIdStore())
            if (GameObject const* const go = kv.second)
                if (goEntries.count(go->GetEntry()) || go->GetGoType() == GAMEOBJECT_TYPE_DOOR ||
                    go->GetGoType() == GAMEOBJECT_TYPE_BUTTON)
                    objects[std::to_string(go->GetEntry()) + ":" + std::to_string(kv.first)] = go->GetGoState();
        std::string gos;
        for (auto const& [key, state] : objects)
            gos += (gos.empty() ? "" : ",") + key + ":" + std::to_string(state);
        std::map<uint32, uint32> alive;
        for (uint32 const entry : npcEntries)
            alive[entry] = 0;
        for (auto const& entry : map->GetObjectsStore().GetElements()._elements._element)
            if (Creature const* const creature = entry.second;
                creature && creature->IsInWorld() && creature->IsAlive() && npcEntries.count(creature->GetEntry()))
                ++alive[creature->GetEntry()];
        std::string npcs;
        for (auto const& [entry, count] : alive)
            npcs += (npcs.empty() ? "" : ",") + std::to_string(entry) + ":" + std::to_string(count);
        std::string save = script->GetSaveData();
        std::replace(save.begin(), save.end(), ' ', '_');
        std::string const line = "DCSTATE " + tag + " " + bot->GetName() + " map=" + std::to_string(map->GetId()) +
                                 " mask=" + std::to_string(script->GetCompletedEncounterMask()) +
                                 " save=" + (save.empty() ? "-" : save) + " boss=" + (bosses.empty() ? "-" : bosses) +
                                 " data=" + (data.empty() ? "-" : data) + " go=" + (gos.empty() ? "-" : gos) +
                                 " npc=" + (npcs.empty() ? "-" : npcs);
        LOG_INFO("playerbots.dungeonclear", "{}", line);
        return line;
    }

    void Tick(uint32 diff)
    {
        if (pending.empty())
            return;
        // Step can start a run, which touches no pending entry; erase the finished ones after.
        for (size_t i = 0; i < pending.size();)
        {
            if (Step(pending[i], diff))
                ++i;
            else
                pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }
}
