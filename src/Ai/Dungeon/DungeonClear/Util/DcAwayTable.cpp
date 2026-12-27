/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcAwayTable.h"

#include <mutex>
#include <unordered_map>

#include "Group.h"
#include "Map.h"
#include "ScriptMgr.h"

namespace
{
    std::mutex g_mutex;
    std::unordered_map<uint32, DcWipeRules::AwayRecord> g_records;  // by instance id

    // The group's record of the instance, null when it has none. Under the lock
    DcWipeRules::AwayRecord* Find(uint32 instanceId, uint32 group)
    {
        auto const found = g_records.find(instanceId);
        return group && found != g_records.end() && found->second.group == group ? &found->second : nullptr;
    }

    // The same, begun anew when the instance has none or another group's. Under the lock
    DcWipeRules::AwayRecord& Make(uint32 instanceId, uint32 group)
    {
        DcWipeRules::AwayRecord& record = g_records[instanceId];
        if (record.group != group)
        {
            record = DcWipeRules::AwayRecord{};
            record.group = group;
        }
        return record;
    }

    // Instance ids and group ids are used again: nothing outlives either
    class AwayTableMapScript : public AllMapScript
    {
    public:
        AwayTableMapScript() : AllMapScript("DcAwayTableMapScript", {ALLMAPHOOK_ON_DESTROY_INSTANCE}) {}

        void OnDestroyInstance(MapInstanced* /*mapInstanced*/, Map* map) override
        {
            std::lock_guard<std::mutex> const guard(g_mutex);
            g_records.erase(map->GetInstanceId());
        }
    };

    class AwayTableGroupScript : public GroupScript
    {
    public:
        AwayTableGroupScript()
            : GroupScript("DcAwayTableGroupScript", {GROUPHOOK_ON_REMOVE_MEMBER, GROUPHOOK_ON_DISBAND})
        {
        }

        void OnRemoveMember(Group* group, ObjectGuid guid, RemoveMethod /*method*/, ObjectGuid /*kicker*/,
                            char const* /*reason*/) override
        {
            uint32 const key = group->GetGUID().GetCounter();
            std::lock_guard<std::mutex> const guard(g_mutex);
            for (auto& [instanceId, record] : g_records)
                if (record.group == key)
                    DcWipeRules::LeavesGroup(record, guid.GetCounter());
        }

        void OnDisband(Group* group) override
        {
            uint32 const key = group->GetGUID().GetCounter();
            std::lock_guard<std::mutex> const guard(g_mutex);
            std::erase_if(g_records, [key](auto const& entry) { return entry.second.group == key; });
        }
    };
}

void DcAwayTable::SetOut(uint32 instanceId, uint32 group, std::vector<uint32> const& members, uint32 owner, uint32 now)
{
    if (!instanceId || !group)
        return;
    std::lock_guard<std::mutex> const guard(g_mutex);
    DcWipeRules::AwayRecord& record = Make(instanceId, group);
    for (uint32 const member : members)
        DcWipeRules::SetsOut(record, member, member == owner, now);
}

void DcAwayTable::Settle(uint32 instanceId, uint32 group, uint32 member, DcWipeRules::Away state)
{
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (DcWipeRules::AwayRecord* const record = Find(instanceId, group))
        DcWipeRules::Settle(*record, member, state);
}

void DcAwayTable::RunBegins(uint32 instanceId, uint32 group)
{
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (DcWipeRules::AwayRecord* const record = Find(instanceId, group))
        DcWipeRules::RunBegins(*record);
}

void DcAwayTable::RunOver(uint32 instanceId, uint32 group, uint32 ownerLeftMs)
{
    if (!instanceId || !group)
        return;
    std::lock_guard<std::mutex> const guard(g_mutex);
    DcWipeRules::AwayRecord& record = Make(instanceId, group);
    record.over = true;
    record.ownerLeftMs = ownerLeftMs;
}

DcWipeRules::AwayRecord DcAwayTable::Of(uint32 instanceId, uint32 group)
{
    std::lock_guard<std::mutex> const guard(g_mutex);
    DcWipeRules::AwayRecord const* const record = Find(instanceId, group);
    return record ? *record : DcWipeRules::AwayRecord{};
}

void AddSC_dungeon_clear_away_table()
{
    new AwayTableMapScript();
    new AwayTableGroupScript();
}
