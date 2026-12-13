/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DUNGEONCLEAR_DCWIPEACTIONS_H
#define _DUNGEONCLEAR_DCWIPEACTIONS_H

#include <vector>
#include "Action.h"
#include "G3D/Vector3.h"
#include "ReviveFromCorpseAction.h"
#include "Trigger.h"

class Player;
struct AreaTrigger;
class PlayerbotAI;

// A wipe in a 5-man run (dungeons WD3b, PLAN §3.7; rules in Util/DcWipeRules.h). The whole party of bots is dead:
// every member releases, runs back as a ghost to the zone line that leads into the run's instance and rises inside
// (the core resurrects a ghost that enters the instance holding its corpse: no teleport, no grant). The run's owner
// holds the run paused until all are back and DungeonClear.WipeRetrySeconds passed, then writes `retry` and goes on
// to the place. A second wipe at the same place ends the run `wiped_out`; the members still run back, rise and leave
// as after a finished run (WD3a). A raid's wipe stays the entrance regroup's (DcRezRecovery).
//
// Threading: each member's way back is on its own run state (DcRunState::wipe): a ghost ticks on the continent's
// map thread while the owner is elsewhere. The first body that sees the wipe marks it for every member on its own
// map (same thread), before any of them released.
namespace DcWipe
{
    // A dead body (not a ghost) on a dungeon map, called by the auto release override before it lets the body
    // release, also with PreventBotRelease off: when every member of its all-bot party is dead and the run is live,
    // writes `wipe all` on the run's owner, decides the wipe (recover or end) and hands every member on the map its
    // way back. Once per wipe; O(party).
    void NoteBody(Player* bot);
}

// The ghost's way back after a wipe. Overrides mod-playerbots' "find corpse" (the same last-registration seam as
// "auto release"): a ghost in recovery off the run's map walks to the zone line on its map that leads into the run's
// map nearest its corpse (a map with several entrances: the one into the corpse's part), along a chained route (a
// graveyard can lie more than one path call away, through caves), and reports it as a player's client does. Past the
// recovery's deadline, or with no such zone line on its map, it gives up (its own run ends wiped out) and takes the
// stock way (the spirit healer). Every other ghost or body gets the stock action.
class DungeonClearFindCorpseAction : public FindCorpseAction
{
public:
    DungeonClearFindCorpseAction(PlayerbotAI* botAI) : FindCorpseAction(botAI) {}

    bool Execute(Event event) override;
    bool isUseful() override;

private:
    // True while the walk back owns the tick; false hands the tick to the stock action.
    bool WalkBack();
    bool GiveUp(char const* why);
    // The entrance into `runMap` on the ghost's map nearest its corpse (ties: nearest the ghost); null: none.
    AreaTrigger const* ChooseEntrance(uint32 runMap) const;
    // The chained route to the trigger, flattened to its waypoints; built at the entrance's choice, and again (a
    // bounded number of times) when the walk along it is refused.
    void BuildRoute(AreaTrigger const* at);
    // One step along the route: a move to the waypoint about kAheadYd ahead. False: refused or the route is spent.
    bool StepAlongRoute();

    // The bot's own walk back (its own action object, its own thread): never read by another bot.
    std::vector<G3D::Vector3> route_;
    size_t routeAt_ = 0;      // the first waypoint not yet passed
    uint32 routeWipeMs_ = 0;  // the recovery (its wipe's sinceMs) and entrance the route belongs to
    uint32 routeTrigger_ = 0;
    uint32 routeBuilds_ = 0;
    uint32 refusedSteps_ = 0;
};

// A member risen after a wipe, or the run's owner holding for the retry. One state read.
class DungeonClearWipeRecoveryTrigger : public Trigger
{
public:
    DungeonClearWipeRecoveryTrigger(PlayerbotAI* botAI) : Trigger(botAI, "dungeon clear wipe recovery", 1) {}

    bool IsActive() override;
};

// A member risen in its run's instance drops its way back (or, when the run ended at this wipe, takes WD3a's way
// out). The owner, risen, holds the run paused until every member stands alive inside and the retry wait passed:
// then the run's cursors reset and it writes `retry`; members still missing at the recovery's deadline end the run
// `wiped_out` and the ones inside leave.
class DungeonClearWipeRecoveryAction : public Action
{
public:
    DungeonClearWipeRecoveryAction(PlayerbotAI* botAI) : Action(botAI, "dungeon clear wipe recovery") {}

    bool Execute(Event event) override;
};

#endif
