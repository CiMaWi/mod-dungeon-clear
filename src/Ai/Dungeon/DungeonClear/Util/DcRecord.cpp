/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcRecord.h"

#include <algorithm>
#include <mutex>
#include <unordered_map>

#include "Ai/Dungeon/DungeonClear/Action/DcWipeActions.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunStop.h"
#include "Ai/Dungeon/DungeonClear/Value/DungeonClearStateValues.h"
#include "Group.h"
#include "Map.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "ScriptMgr.h"
#include "Timer.h"

// Defined here only: the places of other bots are reached through the functions below
struct DcRecord::SeatAccess
{
    static DcRunState& Own(Seat& seat) { return seat.own_; }
    static Instance*& Here(Seat& seat) { return seat.here_; }
    static std::shared_ptr<DcRecordRules::AwayHalf> const& Drives(Seat const& seat) { return seat.drives_; }
    static uint32 MapId(Seat const& seat) { return seat.map_; }
    static uint32 InstanceId(Seat const& seat) { return seat.instance_; }
    static uint32 HereSinceMs(Seat const& seat) { return seat.hereSinceMs_; }
    static bool& Drove(Seat& seat) { return seat.drove_; }

    static void Sit(Seat& seat, Player* bot, Instance const& record)
    {
        seat.bot_ = bot->GetGUID().GetCounter();
        seat.drives_ = record.away;
        seat.map_ = bot->GetMapId();
        seat.instance_ = bot->GetInstanceId();
        seat.drove_ = true;
    }
};

namespace
{
    constexpr char kRecordKey[] = "DungeonClearRecord";

    std::mutex g_mutex;
    // The away halves, by instance id. An entry stays the same object for its instance's life: its record holds it
    std::unordered_map<uint32, std::shared_ptr<DcRecordRules::AwayHalf>> g_away;

    // The instance's away half, listed when it is not. Under the lock
    std::shared_ptr<DcRecordRules::AwayHalf> const& Listed(uint32 instanceId)
    {
        std::shared_ptr<DcRecordRules::AwayHalf>& away = g_away[instanceId];
        if (!away)
            away = std::make_shared<DcRecordRules::AwayHalf>();
        return away;
    }

    // The group's away half of the instance, null when it has none. Under the lock
    DcWipeRules::AwayRecord* Find(uint32 instanceId, uint32 group)
    {
        auto const found = g_away.find(instanceId);
        return group && found != g_away.end() && found->second->record.group == group ? &found->second->record : nullptr;
    }

    // The same, begun anew when the instance has none or another group's. Under the lock
    DcWipeRules::AwayRecord& Make(uint32 instanceId, uint32 group)
    {
        DcWipeRules::AwayRecord& away = Listed(instanceId)->record;
        if (away.group != group)
        {
            away = DcWipeRules::AwayRecord{};
            away.group = group;
        }
        return away;
    }

    uint32 Now() { return std::max<uint32>(getMSTime(), 1u); }

    // The bot's group as the records name it (0: none)
    uint32 GroupKey(Player const* bot)
    {
        Group const* const group = bot->GetGroup();
        return group ? group->GetGUID().GetCounter() : 0;
    }

    using DcRecord::SeatAccess;

    // Null when the module is off
    DcRecord::Seat* SeatOf(PlayerbotAI* botAI)
    {
        AiObjectContext* const context = botAI ? botAI->GetAiObjectContext() : nullptr;
        Value<DcRunState&>* const value = context ? context->GetValue<DcRunState&>(DcKey::RunState) : nullptr;
        return value ? &static_cast<DungeonClearRunStateValue*>(value)->seat : nullptr;
    }

    // The bot's name stands in the record of the run it began
    bool IsDriver(DcRecord::Seat const& seat, Player const* bot)
    {
        return SeatAccess::Drives(seat) && SeatAccess::Drives(seat)->driver == bot->GetGUID().GetCounter();
    }

    // The driver stands in its run's instance
    bool IsInside(DcRecord::Seat& seat, Player* bot)
    {
        DcRecord::Instance* const here = seat.Here(bot);
        return here && here->away == SeatAccess::Drives(seat);
    }

    // The record of the instance the player stands in, null outside one; a person's too
    DcRecord::Instance* RecordHere(Player* bot)
    {
        Map* const map = bot && bot->IsInWorld() ? bot->GetMap() : nullptr;
        if (!map || !map->IsDungeon())
            return nullptr;
        DcRecord::Seat* const seat = SeatOf(GET_PLAYERBOT_AI(bot));
        return seat ? seat->Here(bot) : map->CustomData.Get<DcRecord::Instance>(kRecordKey);
    }

    // The run in the bot's instance has a driver, and it is not on the map
    bool WithoutDriver(DcRecord::Instance const* here, Player* bot)
    {
        return here && here->run.enabled && !DcRecord::DriverHere(bot);
    }

    // Under the lock
    DcRecordRules::Absent LookFor(DcRecord::Instance const& here, Player* bot, uint32 recoveryMs)
    {
        return DcRecordRules::LookForDriver(*here.away, GroupKey(bot), Now(), recoveryMs);
    }

    // Instance ids and group ids are used again: nothing outlives either. The record goes with its Map's CustomData
    class RecordMapScript : public AllMapScript
    {
    public:
        RecordMapScript()
            : AllMapScript("DcRecordMapScript", {ALLMAPHOOK_ON_DESTROY_INSTANCE, ALLMAPHOOK_ON_PLAYER_LEAVE_ALL})
        {
        }

        // On the thread that takes the player off the map, before it is on another: the last moment a driver may read
        // its run
        void OnPlayerLeaveAll(Map* map, Player* player) override
        {
            if (!map->IsDungeon())
                return;
            DcRecord::Seat* const seat = SeatOf(GET_PLAYERBOT_AI(player));
            if (!seat)
                return;
            DcRecord::Instance* const here = SeatAccess::Here(*seat);
            SeatAccess::Here(*seat) = nullptr;
            if (here)
            {
                std::lock_guard<std::mutex> const guard(g_mutex);
                if (here->away->standsBy == player->GetGUID().GetCounter())
                    here->away->standsBy = 0;
            }
            if (!here || here->away != SeatAccess::Drives(*seat) || !IsDriver(*seat, player))
                return;
            here->places = DcRunStop::NoteOf(GET_PLAYERBOT_AI(player)->GetAiObjectContext(), here->run);
            std::lock_guard<std::mutex> const guard(g_mutex);
            DcRecordRules::Deliver(here->run, *here->away);
            DcRecordRules::DriverLeaves(here->run, *here->away, SeatAccess::Own(*seat));
        }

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
                if (away->record.group == key)
                    DcWipeRules::LeavesGroup(away->record, guid.GetCounter());
        }

        void OnDisband(Group* group) override
        {
            uint32 const key = group->GetGUID().GetCounter();
            std::lock_guard<std::mutex> const guard(g_mutex);
            // Emptied, not unlisted: its record keeps holding it
            for (auto& [instanceId, away] : g_away)
                if (away->record.group == key)
                {
                    away->record = DcWipeRules::AwayRecord{};
                    // Nobody is left to come for a run whose driver has logged out
                    if (!away->driver)
                        DcRecordRules::EndOutside(*away, false, Now());
                }
        }
    };
}

DcRecord::Seat::~Seat()
{
    if (!drives_)
        return;
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (drives_->driver == bot_)
        DcRecordRules::Vanishes(*drives_);
}

DcRecord::Instance* DcRecord::Seat::Here(Player* bot)
{
    if (!here_ && bot->IsInWorld())
        if (Map* const map = bot->GetMap(); map && map->IsDungeon())
        {
            here_ = &On(map);
            hereSinceMs_ = Now();
        }
    return here_;
}

DcRunState& DcRecord::Seat::Run(Player* bot)
{
    Instance* const here = Here(bot);
    if (!here || here->away->driver != bot->GetGUID().GetCounter())
        return own_;
    if (here->away->mail)
    {
        std::lock_guard<std::mutex> const guard(g_mutex);
        DcRecordRules::Deliver(here->run, *here->away);
    }
    return here->run;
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

void DcRecord::Drive(PlayerbotAI* botAI)
{
    Seat* const seat = SeatOf(botAI);
    Player* const bot = botAI->GetBot();
    Instance* const here = seat ? seat->Here(bot) : nullptr;
    uint32 const guid = bot->GetGUID().GetCounter();
    if (!here || here->away->driver == guid)
        return;
    std::lock_guard<std::mutex> const guard(g_mutex);
    // One bot drives one run
    if (IsDriver(*seat, bot))
        DcRecordRules::Vanishes(*SeatAccess::Drives(*seat));
    DcRecordRules::Drives(here->run, *here->away, guid, SeatAccess::Own(*seat));
    SeatAccess::Sit(*seat, bot, *here);
}

Player* DcRecord::DriverHere(Player* bot)
{
    Instance const* const here = RecordHere(bot);
    uint32 const guid = here ? here->away->driver.load() : 0;
    if (!guid)
        return nullptr;
    Player* const driver =
        guid == bot->GetGUID().GetCounter() ? bot :
            ObjectAccessor::GetPlayer(bot->GetMap(), ObjectGuid(HighGuid::Player, guid));
    if (!driver || !here->run.enabled)
        return nullptr;
    return driver == bot || (bot->GetGroup() && driver->GetGroup() == bot->GetGroup()) ? driver : nullptr;
}

DcRunState* DcRecord::RunHere(Player* bot)
{
    Instance* const here = RecordHere(bot);
    if (!here || !here->run.enabled)
        return nullptr;
    if (DriverHere(bot))
        return &here->run;
    uint32 const recoveryMs = DcWipe::RecoveryMs(bot);
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (LookFor(*here, bot, recoveryMs).is != DcRecordRules::Driver::Coming)
        return nullptr;
    DcRecordRules::Deliver(here->run, *here->away);
    return &here->run;
}

bool DcRecord::DriverGone(Player* bot)
{
    Instance const* const here = RecordHere(bot);
    if (!here || DriverHere(bot))
        return false;
    uint32 const recoveryMs = DcWipe::RecoveryMs(bot);
    std::lock_guard<std::mutex> const guard(g_mutex);
    return LookFor(*here, bot, recoveryMs).is == DcRecordRules::Driver::Gone;
}

bool DcRecord::DriverLost(Player* bot)
{
    Instance const* const here = RecordHere(bot);
    Seat const* const seat = SeatOf(GET_PLAYERBOT_AI(bot));
    if (!seat || !WithoutDriver(here, bot))
        return false;
    uint32 const recoveryMs = DcWipe::RecoveryMs(bot);
    std::lock_guard<std::mutex> const guard(g_mutex);
    return DcRecordRules::LostDriver(LookFor(*here, bot, recoveryMs), SeatAccess::HereSinceMs(*seat));
}

DcRecordRules::Facts DcRecord::EndWithoutDriver(Map* map, ObjectGuid& driver)
{
    Instance& here = On(map);
    std::lock_guard<std::mutex> const guard(g_mutex);
    uint32 const guid = here.away->driver;
    driver = guid ? ObjectGuid(HighGuid::Player, guid) : ObjectGuid::Empty;
    return DcRecordRules::EndWithoutDriver(here.run, *here.away);
}

bool DcRecord::PassOn(PlayerbotAI* botAI)
{
    Seat* const seat = SeatOf(botAI);
    if (!seat || !IsDriver(*seat, botAI->GetBot()) || IsInside(*seat, botAI->GetBot()))
        return false;
    std::lock_guard<std::mutex> const guard(g_mutex);
    return IsDriver(*seat, botAI->GetBot()) && DcRecordRules::PassesOn(*SeatAccess::Drives(*seat));
}

bool DcRecord::IsPassedOn(Player* bot, bool leads)
{
    Instance const* const here = RecordHere(bot);
    if (!WithoutDriver(here, bot))
        return false;
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (!GroupKey(bot) || here->away->record.group != GroupKey(bot))
        return false;
    return leads ? DcRecordRules::StandsBy(*here->away, bot->GetGUID().GetCounter()) : here->away->passedOn;
}

bool DcRecord::TakeOver(PlayerbotAI* botAI, DcStopRules::Progress& places)
{
    Seat* const seat = SeatOf(botAI);
    Player* const bot = botAI->GetBot();
    Instance* const here = seat ? seat->Here(bot) : nullptr;
    if (!here || !here->run.enabled)
        return false;
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (!DcRecordRules::TakesOver(*here->away, bot->GetGUID().GetCounter()))
        return false;
    SeatAccess::Sit(*seat, bot, *here);
    places = here->places;
    return true;
}

void DcRecord::NoteInside(Map* map)
{
    Instance& here = On(map);
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (here.away->driver)
        here.away->facts = DcRecordRules::FactsOf(here.run);
}

bool DcRecord::TakeLost(PlayerbotAI* botAI)
{
    Seat* const seat = SeatOf(botAI);
    if (!seat || !SeatAccess::Drove(*seat) || IsDriver(*seat, botAI->GetBot()))
        return false;
    SeatAccess::Drove(*seat) = false;
    return true;
}

DcRecordRules::Facts DcRecord::FactsOf(PlayerbotAI* botAI)
{
    Seat* const seat = SeatOf(botAI);
    if (!seat || !IsDriver(*seat, botAI->GetBot()))
        return {};
    if (IsInside(*seat, botAI->GetBot()))
        return DcRecordRules::FactsOf(seat->Run(botAI->GetBot()));
    // Asked again under the lock, as in EndRun and Hold: on the instance's thread another tank may take the name (Drive)
    std::lock_guard<std::mutex> const guard(g_mutex);
    return IsDriver(*seat, botAI->GetBot()) ? SeatAccess::Drives(*seat)->facts : DcRecordRules::Facts{};
}

DcRecordRules::Facts DcRecord::EndRun(PlayerbotAI* botAI, bool left)
{
    Seat* const seat = SeatOf(botAI);
    if (!seat)
        return {};
    SeatAccess::Drove(*seat) = false;
    DcRunState& own = SeatAccess::Own(*seat);
    bool const inside = IsInside(*seat, botAI->GetBot());  // takes the lock itself
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (!IsDriver(*seat, botAI->GetBot()))
    {
        own.Reset();
        return {};
    }
    if (inside)
        return DcRecordRules::EndInside(SeatAccess::Here(*seat)->run, *SeatAccess::Drives(*seat), own);
    own.Reset();
    return DcRecordRules::EndOutside(*SeatAccess::Drives(*seat), left, Now());
}

void DcRecord::Hold(PlayerbotAI* botAI, uint32 point, uint32 sinceMs)
{
    Seat* const seat = SeatOf(botAI);
    if (!seat || !IsDriver(*seat, botAI->GetBot()))
        return;
    if (IsInside(*seat, botAI->GetBot()))
    {
        seat->Run(botAI->GetBot()).BeginWipeHold(point, sinceMs, false);
        return;
    }
    std::lock_guard<std::mutex> const guard(g_mutex);
    if (IsDriver(*seat, botAI->GetBot()))
        DcRecordRules::HoldFromOutside(*SeatAccess::Drives(*seat), point, sinceMs);
}

DcRunState& DcRecord::Driven(PlayerbotAI* botAI)
{
    Player* const bot = botAI->GetBot();
    Seat* const seat = SeatOf(botAI);
    if (!seat || !IsDriver(*seat, bot) || IsInside(*seat, bot))
        return botAI->GetAiObjectContext()->GetValue<DcRunState&>(DcKey::RunState)->Get();
    Map* const map = sMapMgr->FindMap(SeatAccess::MapId(*seat), SeatAccess::InstanceId(*seat));
    Instance* const record = map ? map->CustomData.Get<Instance>(kRecordKey) : nullptr;
    // The instance may be gone and its id used again
    if (!record || record->away != SeatAccess::Drives(*seat))
        return SeatAccess::Own(*seat);
    std::lock_guard<std::mutex> const guard(g_mutex);
    DcRecordRules::Deliver(record->run, *record->away);
    return record->run;
}

void DcRecord::NoteDriven(PlayerbotAI* botAI)
{
    Seat* const seat = SeatOf(botAI);
    if (!seat || !IsDriver(*seat, botAI->GetBot()) || IsInside(*seat, botAI->GetBot()))
        return;
    DcRunState const& run = Driven(botAI);
    if (&run == &SeatAccess::Own(*seat))
        return;
    std::lock_guard<std::mutex> const guard(g_mutex);
    SeatAccess::Drives(*seat)->facts = DcRecordRules::FactsOf(run);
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
