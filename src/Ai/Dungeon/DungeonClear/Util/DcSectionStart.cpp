/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcSectionStart.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Creature.h"
#include "DungeonCatalog.h"
#include "GameObject.h"
#include "Group.h"
#include "InstanceScript.h"
#include "Log.h"
#include "Map.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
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
#include "Ai/Dungeon/DungeonClear/Util/DcRunWing.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSectionPoints.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSectionStartRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.h"

namespace
{
    constexpr float kArrivedYards = 10.0f;
    constexpr uint32 kArriveMaxMs = 10000;
    constexpr uint32 kInstantPasses = 5;  // sweeps in one go: a death can summon at once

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
    uint32 SweepOnce(Map* map, Player const* party, DcSectionRules::Model const& model,
                     DcSectionStartRules::Plan const& plan)
    {
        std::vector<Creature*> victims;
        for (auto const& entry : map->GetObjectsStore().GetElements()._elements._element)
        {
            Creature* const creature = entry.second;
            if (!creature || !creature->IsInWorld() || !creature->IsAlive())
                continue;
            if (!Holds(plan.bossEntries, creature->GetEntry()) && !Holds(plan.killEntries, creature->GetEntry()) &&
                !Killable(creature, party))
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
                 DcSectionStartRules::Plan const& plan)
    {
        uint32 killed = 0;
        for (uint32 pass = 0; pass < kInstantPasses; ++pass)
        {
            uint32 const now = SweepOnce(map, party, model, plan);
            killed += now;
            if (!now)
                break;
        }
        return killed;
    }

    // The doors the plan's events wait on, at their wanted state; the grids holding them loaded first.
    uint32 SetDoors(Map* map, DcSectionStartRules::Plan const& plan)
    {
        std::vector<std::pair<uint32, uint32>> doors;  // GO entry, wanted state
        for (uint32 const id : plan.events)
            if (DungeonEvent const* const event = DungeonEventRegistry::Find(map->GetId(), id))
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
                 "conditional events marked passed; {}",
                 p.botName, p.plan.section, p.plan.count, p.elapsedMs, p.removed, p.plan.latches.size(),
                 p.plan.conditionalDone.size(), start.text);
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
            if (p.sinceSweepMs >= DcSectionStartRules::kSweepEveryMs)
            {
                p.sinceSweepMs = 0;
                if (uint32 const killed = Sweep(map, bot, p.model, p.plan))
                {
                    p.removed += killed;
                    p.quietMs = 0;
                    LOG_INFO("playerbots.dungeonclear", "DCSECTIONSTART {}: {} more creatures removed after {} ms",
                             p.botName, killed, p.elapsedMs);
                }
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
        return DcSectionRules::Build(points, from, hints);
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

    std::string Begin(Player* bot, uint32 section, std::string const& wing)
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

        // The arrival point: the catalogue row of this map and wing, else any row of the map, else the entrance.
        bool haveArrival = false;
        DcSectionRules::Pos arrival;
        if (std::shared_ptr<DungeonCatalog::Catalogue const> const catalogue = DungeonCatalog::Current())
            for (DungeonCatalog::Entry const& entry : catalogue->entries)
            {
                if (entry.mapId != map->GetId() || (haveArrival && entry.row.wing != wing))
                    continue;
                haveArrival = true;
                arrival = {entry.insideX, entry.insideY, entry.insideZ};
                if (entry.row.wing == wing)
                    break;
            }
        std::string refusal;
        DcSectionRules::Model model = BotlessModel(map->GetId(), wing, haveArrival, arrival, refusal);
        if (!refusal.empty())
            return "refused: " + refusal;

        std::vector<DcSectionStartRules::Event> const events = Events(map->GetId(), model);
        DcSectionStartRules::Plan plan = DcSectionStartRules::PlanFor(model, section, events);
        if (!plan.refusal.empty())
            return "refused: " + plan.refusal;
        InstanceScript* const script = instance->GetInstanceScript();
        if (plan.creditMask && !script)
            return "refused: the instance has no script to hold its kill bits";
        if (script && script->GetEncounterCount())
            for (uint32 const entry : plan.bossEntries)
            {
                bool spawned = false;
                for (auto const& kv : sObjectMgr->GetAllCreatureData())
                    if (kv.second.mapid == map->GetId() &&
                        (kv.second.id == entry || kv.second.id2 == entry || kv.second.id3 == entry))
                    {
                        spawned = true;
                        break;
                    }
                if (!spawned)
                    return "refused: boss " + std::to_string(entry) +
                           " before the section has no spawn (a script summons it) and the map's script keeps boss "
                           "states the fixture cannot set";
            }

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
        std::string const text = "section " + std::to_string(section) + "/" + std::to_string(plan.count) + ": " +
                                 std::to_string(DcSectionStartRules::Bits(plan.creditMask)) + " bosses credited, " +
                                 std::to_string(plan.events.size()) + " steps completed, " +
                                 std::to_string(removed) + " creatures removed; doors=" + std::to_string(doors) +
                                 " uses=" + std::to_string(uses) +
                                 " events=" + (eventList.empty() ? "-" : eventList) + " map=" +
                                 std::to_string(map->GetId()) + " instance=" + std::to_string(map->GetInstanceId());
        LOG_INFO("playerbots.dungeonclear", "DCSECTIONSTART {}: {}", bot->GetName(), text);
        return "ok, " + text;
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
