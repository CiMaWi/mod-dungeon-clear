/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcWipeActions.h"

#include <algorithm>
#include <memory>
#include <string>

#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonEventTables.h"
#include "Ai/Dungeon/DungeonClear/Settings/DcSettings.h"
#include "Ai/Dungeon/DungeonClear/Util/DcExitWalk.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPlayerbotCompat.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSmartRest.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"
#include "Ai/Dungeon/DungeonClear/Util/ChunkedPathfinder.h"
#include "Ai/Dungeon/DungeonClear/Util/DcZoneLine.h"
#include "BotTravel.h"
#include "EventLog.h"
#include "Group.h"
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
            inside.marked = memberAI && DcRun::Of(memberAI).away.wiped;
            inside.wayOpen = memberAI && DcRun::Of(memberAI).wipe.active;
            others.push_back(inside);
        }
        return others;
    }

    // Another member stands alive in the bot's instance. `vouching`: only one that can vouch the party lived on while
    // the owner was away (DcWipeRules::AliveInside).
    bool MemberAliveInside(Player* bot, bool vouching) { return DcWipeRules::AliveInside(OthersInside(bot), vouching); }

    // Every member bot on the bot's map gets its way back after the party's wipe (bodies: none released yet).
    // `wiped`: the owner is away, so each also learns that the party died while it was away. The count marked.
    uint32 MarkWays(Player* bot, Map* map, bool leaveAfter, uint32 now, bool wiped)
    {
        uint32 marked = 0;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
            if (!memberAI || member->GetMap() != map)
                continue;
            DcRunState& state = DcRun::Of(memberAI);
            DcWipeRecovery& way = state.wipe;
            way = DcWipeRecovery{};
            way.active = true;
            way.leaveAfter = leaveAfter;
            way.map = map->GetId();
            way.instanceId = map->GetInstanceId();
            way.sinceMs = now;
            if (wiped)
                state.away.wiped = true;
            ++marked;
        }
        return marked;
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
                DcRun::Of(memberAI).away = DcAwayOwner{};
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
                markers.push_back(&DcRun::Of(memberAI).away);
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

bool DcWipe::RunsBack(Player* bot)
{
    Map const* const map = bot ? bot->GetMap() : nullptr;
    return map && map->IsDungeon() && !map->IsRaid() && map->GetId() != DcOculus::MAP_ID && AllBots(bot);
}

void DcWipe::NoteBody(Player* bot, bool heldForRaiser)
{
    Map* const map = bot ? bot->GetMap() : nullptr;
    // A raid's wipe (and the Oculus') is the entrance regroup's (DcRezRecovery::RegroupAtEntrance): one owner.
    if (!map || !map->IsDungeon() || map->IsRaid() || map->GetId() == DcOculus::MAP_ID)
        return;
    PlayerbotAI* const botAI = GET_PLAYERBOT_AI(bot);
    if (!botAI || bot->IsAlive() || bot->HasPlayerFlag(PLAYER_FLAGS_GHOST))
        return;

    // Marked already: the first body hands every member on the map its way back with the wipe's stamp; a body on
    // its own way back has its stamp too.
    DcRunState& self = DcRun::Of(botAI);
    DcWipeRecovery const& own = self.wipe;
    uint32 const now = Now();
    if (own.active && own.instanceId == map->GetInstanceId() &&
        !DcWipeRules::Overdue(own.sinceMs, now, DcWipeRules::kRecoveryMs))
        return;
    if (!AllBots(bot))
        return;

    // The run's owner on this map (dead too or alive: either way on this thread), or away on its own way back (the
    // marker its body left here). No live run: the stock way (spirit healer).
    Player* const owner = DcLeaderSignal::FindRunOwner(bot);
    PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
    bool const ownerHere = ownerAI && owner->GetMap() == map && DcRun::Of(ownerAI).enabled;
    bool const awayLive = DcWipeRules::AwayOwnerLive(self.away, map->GetInstanceId(), now);
    switch (DcWipeRules::OnBody(ownerHere || awayLive, MemberAliveInside(bot, false), heldForRaiser))
    {
        case DcWipeRules::Death::Stock:
        case DcWipeRules::Death::Held:
            return;
        case DcWipeRules::Death::Alone:
        {
            // Its own way back: no row, no hold; the run goes on. The owner's body tells the members on its map that
            // the run waits for it (same map, same thread), so their bodies and the strip keep the run.
            DcWipeRecovery& way = self.wipe;
            way = DcWipeRecovery{};
            way.active = true;
            way.alone = true;
            way.map = map->GetId();
            way.instanceId = map->GetInstanceId();
            way.sinceMs = now;
            bool const isOwner = ownerHere && owner == bot;
            if (isOwner)
            {
                // Outside, the owner cannot read the instance: kept for a `wipe all` row on giving up
                way.point = DcActionShared::RunPoint(ownerAI, map);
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
                        DcRun::Of(memberAI).away = DcAwayOwner{map->GetInstanceId(), now, false};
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
        // The party died while its owner was away: the ways back only; the owner decides the wipe when it rises.
        uint32 const marked = MarkWays(bot, map, false, now, true);
        LOG_INFO("playerbots.dungeonclear",
                 "[DC:{}] party died while the run's owner was away: {} member(s) run back, the owner decides",
                 bot->GetName(), marked);
        return;
    }
    DcRunState& run = DcRun::Of(ownerAI);

    // The place, the wipe row, the decision. A wipe while the party still holds for its retry counts at the same
    // place, so it ends the run.
    uint32 const point = DcActionShared::RunPoint(ownerAI, map);
    DcWipeRules::Next const next = DcWipeRules::OnWipe(run.wipeCount, point);
    // The run's ending wipe: the party regroups, then leaves together (WD.39, DcWalkOutRules *After a wipe*)
    DcWalkOutRules::AtWipe const atWipe =
        DcWalkOutRules::OnWipeDecided(next == DcWipeRules::Next::End, run.wipeHold.active && run.wipeHold.endsRun,
                                      run.wayOut.stage, DcActionShared::IsAllBotParty(owner));
    bool const end = atWipe == DcWalkOutRules::AtWipe::EndNow;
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
        run.wipeHold.endsRun = atWipe == DcWalkOutRules::AtWipe::HoldThenLeave;
    }

    // Every member on this map (every body: the first one to tick marks before any released) gets its way back.
    uint32 const marked = MarkWays(bot, map, end, now, false);
    LOG_INFO("playerbots.dungeonclear", "[DC:{}] party wiped at place {} (wipe {} there) -> {}; {} member(s) run back",
             owner->GetName(), point, wipesThere,
             end ? "run ends wiped out, members leave after"
                 : (run.wipeHold.endsRun ? "the party regroups, then leaves together" : "retry"),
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
    LOG_INFO("playerbots.dungeonclear", "[DC:{}] {}: gives up the run back ({}), takes the spirit healer",
             bot->GetName(), run.wipe.alone ? "own way back" : "wiped", why);
    // The owner's own run (only the owner's is enabled): it cannot come back, so the run ends here, on its thread.
    // After its own way back the members inside leave at their away marker's bound (dungeons WD19).
    // Another member may be on another thread: only its map id is read.
    bool memberInside = false;
    if (Group* const group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref && !memberInside; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            memberInside = member && member != bot && member->GetMapId() == run.wipe.map;
        }
    DcWipeRules::GiveUp const giveUp = DcWipeRules::OnGiveUp(run.enabled, run.wipe.alone, memberInside);
    // The party that died while its owner was away gets its row before the run's end row (WF.13)
    if (DcWipeRules::GiveUpWritesWipe(giveUp, run.wipe.alone))
        EventLog::DungeonRun(bot, run.runMap ? run.runMap : run.wipe.map,
                             DcRunRowRules::WipeWord(DcRezDecision::Reason::Wipe), run.wipe.point);
    run.wipe = DcWipeRecovery{};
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
    DcWipeRecovery& way = DcRun::Of(botAI).wipe;
    if (!way.active || !bot->HasPlayerFlag(PLAYER_FLAGS_GHOST) || bot->GetMapId() == way.map ||
        bot->InBattleground())
        return false;
    if (bot->IsBeingTeleported())
        return true;
    uint32 const now = Now();
    if (DcWipeRules::Overdue(way.sinceMs, now, DcWipeRules::kRecoveryMs))
    {
        if (botAI->GetTravel().HoldsGhostTrip())
            RpgStatus::TripEnded(botAI, StatusEnd::Outcome::TimedOut);
        return GiveUp("past the deadline");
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
    return run.wipe.active || (run.enabled && run.wipeHold.active) || run.away.sinceMs != 0;
}

void DungeonClearWipeRecoveryAction::Risen(DcWipeRecovery const& way, Map* map, uint32 now)
{
    DcRunState& run = DcRun::Of(context);
    bool const owner = run.enabled;
    uint32 const seconds = (now - way.sinceMs) / IN_MILLISECONDS;
    // The run is live for the owner (its own flag); a member cannot see an owner away on another map, so it keeps to
    // the run and its away marker's bound decides. The owner counts only members that did not die while it was away.
    switch (DcWipeRules::OnRisen(owner, way.alone, true, way.leaveAfter, MemberAliveInside(bot, owner)))
    {
        case DcWipeRules::Rise::Leave:
            // The run ended at this wipe: WD3a's way out (the leave rung decides the way, the strip writes `leave`).
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: risen inside after {}s, leaves the instance",
                     bot->GetName(), seconds);
            if (!run.exit)
            {
                auto exit = std::make_shared<DcExitWalk>();
                exit->map = map->GetId();
                exit->instanceId = map->GetInstanceId();
                exit->sinceMs = now;
                run.exit = std::move(exit);
            }
            return;
        case DcWipeRules::Rise::Hold:
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: risen inside after {}s", bot->GetName(), seconds);
            return;
        case DcWipeRules::Rise::Rejoin:
        {
            Player* const runOwner = owner ? bot : DcLeaderSignal::FindRunOwner(bot);
            PlayerbotAI* const ownerAI = runOwner ? GET_PLAYERBOT_AI(runOwner) : nullptr;
            bool const ownerHere = ownerAI && runOwner->GetMap() == map && DcRun::Of(ownerAI).enabled;
            // Back: an owner whose ghost has just come in, or risen but its rise not handled yet, still decides the
            // wipe as it rises (dungeons WD23-ii)
            bool const ownerInside =
                ownerHere && DcWipeRules::OwnerBackInside(runOwner->IsAlive(), DcRun::Of(ownerAI).wipe.active);
            uint32 const point = ownerHere ? DcActionShared::RunPoint(ownerAI, map) : 0;
            // The bosses the members killed meanwhile get their rows first (they fell before this row).
            if (owner)
                WriteMissedBossRows(bot, botAI, map);
            EventLog::DungeonRun(bot, owner && run.runMap ? run.runMap : way.map, DcWipeRules::BackWord(), point);
            if (owner)
            {
                // The members inside stop waiting; the run goes on from where the party stands.
                ClearAway(bot);
                run.OnResume();
                DcRezRecovery::ResetRunCursors(botAI);
            }
            else if (!ownerInside)
            {
                // No owner inside: wait for it (bounded from this member's death), and keep for the owner that the
                // party died meanwhile when nobody alive inside can vouch that it lived on (dungeons WD23-ii).
                if (!run.away.sinceMs || run.away.instanceId != map->GetInstanceId())
                    run.away = DcAwayOwner{map->GetInstanceId(), way.sinceMs, false};
                if (DcWipeRules::PartyDiedMeanwhile(OthersInside(bot)))
                    run.away.wiped = true;
            }
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] own way back: risen inside after {}s -> back{}",
                     bot->GetName(), seconds, owner || ownerInside ? "" : " (waits for the run's owner)");
            return;
        }
        case DcWipeRules::Rise::Wipe:
        {
            // The party died while the owner was away: the wipe is decided now, on the owner's own thread.
            // A boss the members killed before they died gets its rows first.
            WriteMissedBossRows(bot, botAI, map);
            uint32 const point = DcActionShared::RunPoint(botAI, map);
            DcWalkOutRules::AtWipe const atWipe = DcWalkOutRules::OnWipeDecided(
                DcWipeRules::OnWipe(run.wipeCount, point) == DcWipeRules::Next::End,
                run.wipeHold.active && run.wipeHold.endsRun, run.wayOut.stage, DcActionShared::IsAllBotParty(bot));
            bool const end = atWipe == DcWalkOutRules::AtWipe::EndNow;
            EventLog::DungeonRun(bot, run.runMap ? run.runMap : map->GetId(),
                                 DcRunRowRules::WipeWord(DcRezDecision::Reason::Wipe), point);
            ClearAway(bot);
            LOG_INFO(
                "playerbots.dungeonclear",
                "[DC:{}] own way back: risen inside after {}s, the party died meanwhile at place {} -> {}",
                bot->GetName(), seconds, point,
                end ? "run ends wiped out"
                    : (atWipe == DcWalkOutRules::AtWipe::HoldThenLeave ? "regroup, then leave together" : "retry"));
            if (end)
            {
                DcActionShared::DisableDungeonClear(botAI,
                                                    "The party wiped twice at the same place \xe2\x80\x94 dungeon "
                                                    "clear ended. Type 'dc on' when ready to try again.",
                                                    DcRunRowRules::End::WipedOut);
                DcActionShared::BeginLeaving(bot);
                return;
            }
            run.paused = true;
            run.pauseReason = "regrouping after a wipe";
            run.pausedDoor = ObjectGuid::Empty;
            run.wipeHold = DcWipeHold{};
            run.wipeHold.active = true;
            run.wipeHold.point = point;
            run.wipeHold.sinceMs = now;
            run.wipeHold.endsRun = atWipe == DcWalkOutRules::AtWipe::HoldThenLeave;
            return;
        }
    }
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
        DcWipeRecovery const way = run.wipe;
        bool const inside = map->GetId() == way.map && map->GetInstanceId() == way.instanceId;
        // Alive anywhere else: the way back is over (risen by the healer, or in another instance).
        run.wipe = DcWipeRecovery{};
        if (inside)
            Risen(way, map, now);
    }

    // A member alive inside while its run's owner is away on its own way back: the owner back inside ends the wait;
    // past the bound (the owner gave up: the run failed) the member leaves (WD.23's walk out).
    if (run.away.sinceMs && !run.enabled)
    {
        Player* const owner = DcLeaderSignal::FindRunOwner(bot);
        PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
        // Back once its rise is handled: the marks stay for that rise to read (dungeons WD23-ii)
        if (ownerAI && owner->GetMap() == map &&
            DcWipeRules::OwnerBackInside(owner->IsAlive(), DcRun::Of(ownerAI).wipe.active))
            DcWipeRules::EndAwayWait(run.away);  // kept boss credits stay for the owner's rise to write
        else if (!DcWipeRules::AwayOwnerLive(run.away, map->GetInstanceId(), now))
        {
            bool const inside = map->GetInstanceId() == run.away.instanceId;
            run.away = DcAwayOwner{};
            if (inside)
            {
                LOG_INFO("playerbots.dungeonclear", "[DC:{}] the run's owner never came back: leaves the instance",
                         bot->GetName());
                DcActionShared::BeginLeaving(bot);
                return true;
            }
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
    DcWipeRules::Hold const step =
        DcWipeRules::HoldStep(allBack, run.wipeHold.allBackSinceMs, run.wipeHold.sinceMs, now, waitMs);
    // The run ends at this hold (its wipe ended it, or members stayed missing): the party leaves together when the
    // leader finds a door (WD.39, DcWalkOutRules *After a wipe*)
    bool const retryDue = step == DcWipeRules::Hold::Retry;
    bool const missing = step == DcWipeRules::Hold::End;
    bool const allBots = DcActionShared::IsAllBotParty(bot);
    DcWalkOutRules::Leg leg;
    bool const asked =
        DcWalkOutRules::AsksDoorAfterHold(retryDue, missing, run.wipeHold.endsRun, run.wayOut.stage, allBots);
    uint32 const door = asked && DcActionShared::ChoosePartyDoor(bot, leg) ? leg.door : 0;
    switch (DcWalkOutRules::OnHoldStep(retryDue, missing, run.wipeHold.endsRun, run.wayOut.stage, allBots, door))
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
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] wiped: all back after {}s -> retry at place {}",
                     bot->GetName(), (now - run.wipeHold.sinceMs) / IN_MILLISECONDS, point);
            run.wipeHold = DcWipeHold{};
            run.OnResume();
            DcRezRecovery::ResetRunCursors(botAI);
            if (DcSmartRest::Enabled(bot))
                DcSmartRest::BeginRest(run);
            EventLog::DungeonRun(bot, runMap, DcWipeRules::RetryWord(), point);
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
