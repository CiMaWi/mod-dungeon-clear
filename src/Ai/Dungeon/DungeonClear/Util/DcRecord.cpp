/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcRecord.h"

#include <mutex>
#include <unordered_map>

#include "Group.h"
#include "Map.h"
#include "ScriptMgr.h"

namespace
{
    constexpr char kRecordKey[] = "DungeonClearRecord";

    std::mutex g_mutex;
    // The away halves, by instance id. An entry stays the same object for its instance's life: its record holds it
    std::unordered_map<uint32, std::shared_ptr<DcWipeRules::AwayRecord>> g_away;

    // The instance's away half, listed when it is not. Under the lock
    std::shared_ptr<DcWipeRules::AwayRecord> const& Listed(uint32 instanceId)
    {
        std::shared_ptr<DcWipeRules::AwayRecord>& away = g_away[instanceId];
        if (!away)
            away = std::make_shared<DcWipeRules::AwayRecord>();
        return away;
    }

    // The group's away half of the instance, null when it has none. Under the lock
    DcWipeRules::AwayRecord* Find(uint32 instanceId, uint32 group)
    {
        auto const found = g_away.find(instanceId);
        return group && found != g_away.end() && found->second->group == group ? found->second.get() : nullptr;
    }

    // The same, begun anew when the instance has none or another group's. Under the lock
    DcWipeRules::AwayRecord& Make(uint32 instanceId, uint32 group)
    {
        DcWipeRules::AwayRecord& away = *Listed(instanceId);
        if (away.group != group)
        {
            away = DcWipeRules::AwayRecord{};
            away.group = group;
        }
        return away;
    }

    // Instance ids and group ids are used again: nothing outlives either. The record goes with its Map's CustomData
    class RecordMapScript : public AllMapScript
    {
    public:
        RecordMapScript() : AllMapScript("DcRecordMapScript", {ALLMAPHOOK_ON_DESTROY_INSTANCE}) {}

        void OnDestroyInstance(MapInstanced* /*mapInstanced*/, Map* map) override
        {
            std::lock_guard<std::mutex> const guard(g_mutex);
            g_away.erase(map->GetInstanceId());
        }
    };

    class RecordGroupScript : public GroupScript
    {
    public:
        RecordGroupScript()
            : GroupScript("DcRecordGroupScript", {GROUPHOOK_ON_REMOVE_MEMBER, GROUPHOOK_ON_DISBAND})
        {
        }

        void OnRemoveMember(Group* group, ObjectGuid guid, RemoveMethod /*method*/, ObjectGuid /*kicker*/,
                            char const* /*reason*/) override
        {
            uint32 const key = group->GetGUID().GetCounter();
            std::lock_guard<std::mutex> const guard(g_mutex);
            for (auto& [instanceId, away] : g_away)
                if (away->group == key)
                    DcWipeRules::LeavesGroup(*away, guid.GetCounter());
        }

        void OnDisband(Group* group) override
        {
            uint32 const key = group->GetGUID().GetCounter();
            std::lock_guard<std::mutex> const guard(g_mutex);
            // Emptied, not unlisted: its record keeps holding it
            for (auto& [instanceId, away] : g_away)
                if (away->group == key)
                    *away = DcWipeRules::AwayRecord{};
        }
    };
}

DcRecord::Instance& DcRecord::On(Map* map)
{
    Instance& record = *map->CustomData.GetDefault<Instance>(kRecordKey);
    if (!record.away)
    {
        std::lock_guard<std::mutex> const guard(g_mutex);
        record.away = Listed(map->GetInstanceId());
    }
    return record;
}

void DcRecord::SetOut(Map* map, uint32 group, std::vector<uint32> const& members, uint32 owner, uint32 now)
{
    uint32 const instanceId = map->GetInstanceId();
    if (!instanceId || !group)
        return;
    On(map);
    std::lock_guard<std::mutex> const guard(g_mutex);
    DcWipeRules::AwayRecord& away = Make(instanceId, group);
    for (uint32 const member : members)
        DcWipeRules::SetsOut(away, member, member == owner, now);
}

void DcRecord::Settle(uint32 instanceId, uint32 group, uint32 member, DcWipeRules::Away state)
{
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (DcWipeRules::AwayRecord* const away = Find(instanceId, group))
        DcWipeRules::Settle(*away, member, state);
}

void DcRecord::RunBegins(Map* map, uint32 group)
{
    uint32 const instanceId = map->GetInstanceId();
    if (!instanceId || !group)
        return;
    On(map);
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (DcWipeRules::AwayRecord* const away = Find(instanceId, group))
        DcWipeRules::RunBegins(*away);
}

void DcRecord::RunOver(uint32 instanceId, uint32 group, uint32 ownerLeftMs)
{
    if (!instanceId || !group)
        return;
    std::lock_guard<std::mutex> const guard(g_mutex);
    DcWipeRules::AwayRecord& away = Make(instanceId, group);
    away.over = true;
    away.ownerLeftMs = ownerLeftMs;
}

DcWipeRules::AwayRecord DcRecord::AwayOf(uint32 instanceId, uint32 group)
{
    std::lock_guard<std::mutex> const guard(g_mutex);
    DcWipeRules::AwayRecord const* const away = Find(instanceId, group);
    return away ? *away : DcWipeRules::AwayRecord{};
}

void AddSC_dungeon_clear_record()
{
    new RecordMapScript();
    new RecordGroupScript();
}
