/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcWipeActions.h"

#include <algorithm>
#include <memory>

#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonEventTables.h"
#include "Ai/Dungeon/DungeonClear/Settings/DcSettings.h"
#include "Ai/Dungeon/DungeonClear/Util/DcExitWalk.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPlayerbotCompat.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"
#include "Ai/Dungeon/DungeonClear/Util/ChunkedPathfinder.h"
#include "Ai/Dungeon/DungeonClear/Util/DcZoneLine.h"
#include "EventLog.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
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

    // The ghost's walk back along its chained route (geometry, not tuning): a move aims about kAheadYd along the
    // route, far below one path call's reach (~296 yd); a waypoint within kPassedYd of the ghost, among the next
    // kPassedLookAhead, is passed; two arrival points within kSameArrivalYd are one entrance. Refused moves in a
    // row rebuild the route from where the ghost stands, at most kMaxRouteBuilds builds per entrance.
    constexpr float kAheadYd = 40.0f;
    constexpr float kPassedYd = 5.0f;
    constexpr size_t kPassedLookAhead = 24;
    constexpr float kSameArrivalYd = 5.0f;
    constexpr uint32 kRefusalsToRebuild = 5;
    constexpr uint32 kMaxRouteBuilds = 3;

    // Every online member of the bot's group is a bot (no player decides for it) and none is alive: a released
    // ghost on another map counts as dead. A solo bot is no party.
    bool PartyWiped(Player* bot)
    {
        Group* const group = bot->GetGroup();
        if (!group)
            return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (!member)
                continue;
            if (!GET_PLAYERBOT_AI(member) || DcPlayerbotCompat::IsSelfBot(member) || member->IsAlive())
                return false;
        }
        return true;
    }

    // Every online member stands alive in the owner's instance (the same map object). A member on another map is
    // only compared, never read further.
    bool AllBackInside(Player* owner)
    {
        Map const* const map = owner->GetMap();
        Group* const group = owner->GetGroup();
        if (!group)
            return owner->IsAlive();
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (member && (!member->IsInWorld() || member->GetMap() != map || !member->IsAlive()))
                return false;
        }
        return true;
    }
}

void DcWipe::NoteBody(Player* bot)
{
    Map* const map = bot ? bot->GetMap() : nullptr;
    // A raid's wipe (and the Oculus') is the entrance regroup's (DcRezRecovery::RegroupAtEntrance): one owner.
    if (!map || !map->IsDungeon() || map->IsRaid() || map->GetId() == DcOculus::MAP_ID)
        return;
    PlayerbotAI* const botAI = GET_PLAYERBOT_AI(bot);
    if (!botAI || bot->IsAlive() || bot->HasPlayerFlag(PLAYER_FLAGS_GHOST))
        return;

    // Marked already: the first body hands every member on the map its way back with the wipe's stamp.
    DcWipeRecovery const& own = DcRun::Of(botAI).wipe;
    uint32 const now = Now();
    if (own.active && own.instanceId == map->GetInstanceId() &&
        !DcWipeRules::Overdue(own.sinceMs, now, DcWipeRules::kRecoveryMs))
        return;
    if (!PartyWiped(bot))
        return;

    // The run's owner on this map (dead too, so on this thread). No live run: the stock way (spirit healer).
    Player* const owner = DcLeaderSignal::FindRunOwner(bot);
    PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
    if (!ownerAI || owner->GetMap() != map)
        return;
    DcRunState& run = DcRun::Of(ownerAI);
    if (!run.enabled)
        return;

    // The place, the wipe row, the decision. A wipe while the party still holds for its retry counts at the same
    // place, so it ends the run.
    uint32 const point = DcActionShared::RunPoint(ownerAI, map);
    DcWipeRules::Next const next = DcWipeRules::OnWipe(run.wipeCount, point);
    bool const end = next == DcWipeRules::Next::End;
    uint32 const wipesThere = run.wipeCount.wipes;  // read before the end's reset clears it
    EventLog::DungeonRun(owner, run.runMap ? run.runMap : map->GetId(),
                         DcRunRowRules::WipeWord(DcRezDecision::Reason::Wipe), point);
    if (end)
        DcActionShared::DisableDungeonClear(ownerAI,
                                            "The party wiped twice at the same place \xe2\x80\x94 dungeon clear "
                                            "ended. Type 'dc on' when ready to try again.",
                                            DcRunRowRules::End::WipedOut);
    else
    {
        // The run stays enabled and paused: every rung of the driver (pull, advance, the party-died and rez verdicts)
        // holds until the owner's hold resumes it.
        run.paused = true;
        run.pauseReason = "regrouping after a wipe";
        run.pausedDoor = ObjectGuid::Empty;
        run.wipeHold = DcWipeHold{};
        run.wipeHold.active = true;
        run.wipeHold.point = point;
        run.wipeHold.sinceMs = now;
    }

    // Every member on this map (every body: the first one to tick marks before any released) gets its way back.
    uint32 marked = 0;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* const member = ref->GetSource();
        PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
        if (!memberAI || member->GetMap() != map)
            continue;
        DcWipeRecovery& way = DcRun::Of(memberAI).wipe;
        way = DcWipeRecovery{};
        way.active = true;
        way.leaveAfter = end;
        way.map = map->GetId();
        way.instanceId = map->GetInstanceId();
        way.sinceMs = now;
        ++marked;
    }
    LOG_INFO("playerbots.dungeonclear", "[DC:{}] party wiped at place {} (wipe {} there) -> {}; {} member(s) run back",
             owner->GetName(), point, wipesThere, end ? "run ends wiped out, members leave after" : "retry",
             marked);
}

bool DungeonClearFindCorpseAction::isUseful()
{
    DcWipeRecovery const& way = DcRun::Of(botAI).wipe;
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
    LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: gives up the run back ({}), takes the spirit healer",
             bot->GetName(), why);
    run.wipe = DcWipeRecovery{};
    // The owner's own run (only the owner's is enabled): it cannot come back, so the run ends here, on its thread.
    if (run.enabled)
        DcActionShared::DisableDungeonClear(botAI,
                                            "Couldn't get back into the dungeon after the wipe \xe2\x80\x94 dungeon "
                                            "clear ended.",
                                            DcRunRowRules::End::WipedOut);
    return false;
}

bool DungeonClearFindCorpseAction::WalkBack()
{
    DcWipeRecovery& way = DcRun::Of(botAI).wipe;
    if (!way.active || !bot->HasPlayerFlag(PLAYER_FLAGS_GHOST) || bot->GetMapId() == way.map ||
        bot->InBattleground())
        return false;
    if (bot->IsBeingTeleported())
        return true;
    uint32 const now = Now();
    if (DcWipeRules::Overdue(way.sinceMs, now, DcWipeRules::kRecoveryMs))
        return GiveUp("past the deadline");

    // The entrance: the zone line on this map into the run's map nearest the corpse, chosen once.
    AreaTrigger const* at = way.triggerId ? sObjectMgr->GetAreaTrigger(way.triggerId) : nullptr;
    if (!at || at->map != bot->GetMapId())
    {
        at = ChooseEntrance(way.map);
        if (!at)
            return GiveUp("no entrance on this map");
        way.triggerId = at->entry;
        way.triggerSentMs = 0;
        LOG_INFO("playerbots.dungeonclear",
                 "[DC:{}] wiped: the ghost walks back to the entrance (trigger {}, {:.0f} yd)", bot->GetName(),
                 at->entry, bot->GetExactDist(at->x, at->y, at->z));
    }

    if (bot->IsInAreaTriggerRadius(at))
    {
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

    if (routeWipeMs_ != way.sinceMs || routeTrigger_ != way.triggerId)
    {
        routeWipeMs_ = way.sinceMs;
        routeTrigger_ = way.triggerId;
        routeBuilds_ = 0;
        BuildRoute(at);
    }
    if (IsWaitingForLastMove(MovementPriority::MOVEMENT_NORMAL))
        return true;
    if (StepAlongRoute())
        return true;
    // The route's end (as close as the navmesh goes) or no route: step for the trigger itself.
    if (routeAt_ >= route_.size() && !IsDuplicateMove(at->x, at->y, at->z) &&
        MoveTo(bot->GetMapId(), at->x, at->y, at->z, false, false))
        return true;
    // Refused: a few refusals in a row rebuild the route from where the ghost stands (bounded); the recovery's
    // deadline bounds the rest. The stock way would take the spirit healer, which ends the recovery.
    if (++refusedSteps_ >= kRefusalsToRebuild && routeBuilds_ < kMaxRouteBuilds)
        BuildRoute(at);
    LOG_DEBUG("playerbots.dungeonclear", "[DC:{}] wiped: the walk to the entrance trigger {} was refused",
              bot->GetName(), way.triggerId);
    return true;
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

void DungeonClearFindCorpseAction::BuildRoute(AreaTrigger const* at)
{
    ++routeBuilds_;
    refusedSteps_ = 0;
    route_.clear();
    routeAt_ = 0;
    ChunkedPathfinder::Result const built = ChunkedPathfinder::Build(bot, bot->GetMapId(), 0, at->x, at->y, at->z);
    for (PathSegment const& segment : built.segments)
    {
        if (segment.polyline.empty())
            route_.emplace_back(segment.ex, segment.ey, segment.ez);
        else
            route_.insert(route_.end(), segment.polyline.begin(), segment.polyline.end());
    }
    LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: route to the entrance trigger {} {} ({} waypoints, build {})",
             bot->GetName(), at->entry,
             built.complete ? "complete" : (built.reachable ? "partial" : "none: " + built.failureReason),
             route_.size(), routeBuilds_);
}

bool DungeonClearFindCorpseAction::StepAlongRoute()
{
    // Waypoints the ghost has reached (within kPassedYd, a short look ahead, so a cut corner counts) are passed.
    for (size_t i = routeAt_; i < route_.size() && i < routeAt_ + kPassedLookAhead; ++i)
        if (bot->GetExactDist2d(route_[i].x, route_[i].y) < kPassedYd)
            routeAt_ = i + 1;
    if (routeAt_ >= route_.size())
        return false;
    // The waypoint about kAheadYd along the route: each move stays far below one path call's reach.
    size_t target = routeAt_;
    float along = bot->GetExactDist(route_[routeAt_].x, route_[routeAt_].y, route_[routeAt_].z);
    while (target + 1 < route_.size())
    {
        float const leg = (route_[target + 1] - route_[target]).length();
        if (along + leg > kAheadYd)
            break;
        along += leg;
        ++target;
    }
    G3D::Vector3 const& to = route_[target];
    if (IsDuplicateMove(to.x, to.y, to.z))
        return true;
    if (MoveTo(bot->GetMapId(), to.x, to.y, to.z, false, false))
    {
        refusedSteps_ = 0;
        return true;
    }
    G3D::Vector3 const& next = route_[routeAt_];
    if (target != routeAt_ && MoveTo(bot->GetMapId(), next.x, next.y, next.z, false, false))
    {
        refusedSteps_ = 0;
        return true;
    }
    return false;
}

bool DungeonClearWipeRecoveryTrigger::IsActive()
{
    if (!bot || !bot->IsAlive())
        return false;
    DcRunState const& run = DcRun::Of(context);
    return run.wipe.active || (run.enabled && run.wipeHold.active);
}

bool DungeonClearWipeRecoveryAction::Execute(Event /*event*/)
{
    DcRunState& run = DcRun::Of(context);
    Map* const map = bot->GetMap();
    if (!bot->IsAlive() || !map)
        return false;
    uint32 const now = Now();

    // A member risen inside its run's instance is back. When the run ended at this wipe, it leaves (WD3a's way out;
    // the leave rung decides the way and the strip writes the `leave` row).
    if (run.wipe.active)
    {
        bool const inside = map->GetId() == run.wipe.map && map->GetInstanceId() == run.wipe.instanceId;
        bool const leave = inside && run.wipe.leaveAfter;
        if (inside)
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: risen inside after {}s{}", bot->GetName(),
                     (now - run.wipe.sinceMs) / IN_MILLISECONDS, leave ? ", leaves the instance" : "");
        // Alive anywhere else: the way back is over (risen by the healer, or in another instance).
        run.wipe = DcWipeRecovery{};
        if (leave && !run.exit)
        {
            auto exit = std::make_shared<DcExitWalk>();
            exit->map = map->GetId();
            exit->instanceId = map->GetInstanceId();
            exit->sinceMs = now;
            run.exit = std::move(exit);
        }
    }

    if (!run.enabled || !run.wipeHold.active)
        return false;

    // The owner's hold: all back and the wait passed -> retry; members missing past the deadline -> the run ends.
    bool const allBack = AllBackInside(bot);
    if (!allBack)
        run.wipeHold.allBackSinceMs = 0;
    else if (!run.wipeHold.allBackSinceMs)
        run.wipeHold.allBackSinceMs = now;
    uint32 const waitMs = DcSettings::GetUInt(bot, "WipeRetrySeconds") * IN_MILLISECONDS;
    uint32 const point = run.wipeHold.point;
    uint32 const runMap = run.runMap ? run.runMap : map->GetId();
    switch (DcWipeRules::HoldStep(allBack, run.wipeHold.allBackSinceMs, run.wipeHold.sinceMs, now, waitMs))
    {
        case DcWipeRules::Hold::Retry:
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: all back after {}s -> retry at place {}",
                     bot->GetName(), (now - run.wipeHold.sinceMs) / IN_MILLISECONDS, point);
            run.wipeHold = DcWipeHold{};
            run.OnResume();
            DcRezRecovery::ResetRunCursors(botAI);
            EventLog::DungeonRun(bot, runMap, DcWipeRules::RetryWord(), point);
            return true;
        case DcWipeRules::Hold::End:
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: members still missing after {}s -> run ends",
                     bot->GetName(), (now - run.wipeHold.sinceMs) / IN_MILLISECONDS);
            run.wipeHold = DcWipeHold{};
            DcActionShared::DisableDungeonClear(botAI,
                                                "Not everyone made it back after the wipe \xe2\x80\x94 dungeon clear "
                                                "ended.",
                                                DcRunRowRules::End::WipedOut);
            DcActionShared::BeginLeaving(bot);
            return true;
        default:
            return false;
    }
}
