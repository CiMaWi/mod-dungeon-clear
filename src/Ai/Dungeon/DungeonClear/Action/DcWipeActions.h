/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DUNGEONCLEAR_DCWIPEACTIONS_H
#define _DUNGEONCLEAR_DCWIPEACTIONS_H

#include <string>
#include <vector>
#include "Action.h"
#include "ReleaseSpiritAction.h"
#include "ReviveFromCorpseAction.h"
#include "TravelMgr.h"
#include "Trigger.h"

class Map;
class Player;
struct AreaTrigger;
struct DcWipeRecovery;
class PlayerbotAI;

// A wipe in a 5-man run (dungeons WD3b, PLAN §3.7; rules in Util/DcWipeRules.h). The whole party of bots is dead:
// every member releases, runs back as a ghost to the zone line that leads into the run's instance and rises inside
// (the core resurrects a ghost that enters the instance holding its corpse: no teleport, no grant). The run's owner
// holds the run paused until all are back and DungeonClear.WipeRetrySeconds passed, then writes `retry` and goes on
// to the place. A body that can raise itself and then the others saves the run back (dungeons-4 WJ20b). A second wipe
// at the same place ends the run `wiped_out`; the members still run back, rise and leave as after a finished run
// (WD3a). A raid with a purpose runs back the same way (PvE development WPE41): it is down once nobody fights and
// nine tenths of it lie (DcWipeRules::RaidDown), its few survivors wait inside, its tries are counted per boss, and at
// the bound it goes on with nine tenths. A raid without one (a test run) and the Oculus keep the entrance regroup
// (DcRezRecovery). In a dungeon party with a
// person (groups-3 GC17) the bots run back the same way, the hold counts only them and ends on the person's answer,
// and no wipe ends the run. A ghost of a party of bots whose run is over, or that has no party any more, takes the
// spirit healer instead of walking in (dungeons-4 WJ1a).
//
// Threading: each member's way back is on its own state (DcOwnState::wipe): a ghost ticks on the continent's
// map thread while the owner is elsewhere. The first body that sees the wipe marks it for every member on its own
// map (same thread), before any of them released. What the others must know of it goes through Util/DcRecord.h.
namespace DcWipe
{
    // A dead body (not a ghost) on a dungeon map, called by the auto release override before it lets the body
    // release, also with PreventBotRelease off; `heldForRaiser`: the override's hold still waits for a raiser. By
    // DcWipeRules::OnBody: nobody of its all-bot party alive inside and the run live -> the wipe, wherever the run's
    // owner is: `wipe all` on the owner (outside: on this body), the wipe decided (recover or end) and every member on
    // the map its way back. A member alive inside and no raiser coming -> the body's own way back (`alone`). A wipe
    // with a body that can raise itself and then the others gives no way back: the bodies lie for it
    // (DcWipeRules::OnRiserHold, asked here by every one of them), and those still dead when that ends run back.
    // Once per death, the lying bodies on every call; O(party).
    void NoteBody(Player* bot, bool heldForRaiser);

    // The bot, a body, lies for one that raises itself after the party's wipe (dungeons-4 WJ20b). O(party).
    bool RiserHolds(Player* bot);

    // The bot lies in such a hold and gives up its own self-resurrection: before it releases, it gets its way back, and
    // when the others lay only for it, so do they.
    void RiserReleases(Player* bot);

    // A raid with a purpose is down (the recovery's verdict Regroup), seen by any member on its owner's map, a body or
    // a survivor: the wipe as NoteBody decides it. False: not such a raid, no live run, or it is decided already.
    bool NoteRaidWipe(Player* bot);

    // A person died: the last one of a purpose's party alive inside, and it has no body that asks (NoteBody). The
    // death hook's, on the instance's thread.
    void NotePersonDied(Player* person);

    // The bot's death is this rule's (a 5-man dungeon, not the Oculus, DcWipeRules::BotsRunBack: a party of bots or a
    // person's dungeon party; a raid with a purpose): a release there runs back and rejoins, so the death funnel does
    // not end the run for want of a raiser (dungeons WD19). O(party).
    bool RunsBack(Player* bot);

    // The bot's group has a dungeon purpose with a person (groups-3 GC17). One read of the published view.
    bool WithPerson(Player* bot);

    // Asks for the bot what its party does about members away, into its DcRunState (awayAnswer) and DcOwnState
    // (ownerLeft). A living bot in a 5-man dungeon or a raid with a purpose, on its own tick; one locked lookup, at
    // most every kAwayAskMs.
    // True: the recovery action has something to do for it (leave, or stand still for a wait that begins).
    bool AskAway(PlayerbotAI* botAI);

    // The leader's wait for a member on its way back holds this action (dungeons-4 WJ1b): one that goes to a fight,
    // with no pull or event of the leader in progress. Reads the leader's own state only.
    bool WaitHolds(PlayerbotAI* botAI, std::string const& action);

    // DungeonClear.WipeRecoverSeconds in milliseconds: the bound of a way back and of the waits for it.
    uint32 RecoveryMs(Player* bot);
}

// A body that raises itself. Overrides mod-playerbots' "self resurrect" (the same seam as "auto release"): it asks on
// every tick, the other bodies only every few seconds, so it could stand before any of them has seen the wipe.
class DungeonClearSelfResurrectAction : public SelfResurrectAction
{
public:
    DungeonClearSelfResurrectAction(PlayerbotAI* botAI) : SelfResurrectAction(botAI) {}

    bool Execute(Event event) override;
};

// The ghost's way back after a wipe. Overrides mod-playerbots' "find corpse" (the same last-registration seam as
// "auto release"): a ghost in recovery off the run's map takes its trip (walks, lifts, area triggers) to the zone line
// on its map that leads into the run's map nearest its corpse (a map with several entrances: the one into the corpse's
// part), and reports it as a player's client does. Past the recovery's deadline, its run over, with no such zone line
// on its map or with no way there, it gives up (its own run ends wiped out) and takes the stock way (the spirit
// healer). Every other ghost or body gets the stock action.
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
    // Where the ghost's trip to `entrance` ends: the open floor before the door, where the exit of `runMap` nearest it
    // sets a player down (the trigger's centre can lie on floor no walk reaches). No exit lands beside it: the centre.
    WorldPosition OutsideOf(AreaTrigger const* entrance, uint32 runMap) const;

    // The bot's own walk back (its own action object, its own thread): never read by another bot.
    uint32 tripFor_ = 0;        // the recovery (its wipe's sinceMs) the trip was begun for; 0: none
    bool tripArrived_ = false;  // that trip's end was read as arrived
};

// A member risen after a wipe or its own way back, the run's owner holding for the retry, or a member that waits for
// its owner's way back, else DcWipe::AskAway.
class DungeonClearWipeRecoveryTrigger : public Trigger
{
public:
    DungeonClearWipeRecoveryTrigger(PlayerbotAI* botAI) : Trigger(botAI, "dungeon clear wipe recovery", 1) {}

    bool IsActive() override;
};

// A member risen in its run's instance drops its way back (or, when the run ended at this wipe, takes WD3a's way
// out). The owner, risen, holds the run paused until every member stands alive inside and the retry wait passed:
// then the run's cursors reset and it writes `retry`; members still missing at the recovery's deadline end the run
// `wiped_out` and the ones inside leave. After its own way back (dungeons WD19, DcWipeRules::OnRisen) a member writes
// `back` and goes on with the run; the owner also resets the run's cursors, or, when the
// party was wiped while it was away, holds as after any wipe. A member alive inside whose owner is away leaves
// once the owner gave up or the run is over, at the latest past the bound (DcRecord::DriverLost).
// The owner whose member is not coming back, with too few left inside, takes the party out (DcWipeRules::PartyAnswer);
// members whose owner left the instance and ended the run leave too.
class DungeonClearWipeRecoveryAction : public Action
{
public:
    DungeonClearWipeRecoveryAction(PlayerbotAI* botAI) : Action(botAI, "dungeon clear wipe recovery") {}

    bool Execute(Event event) override;

private:
    // Risen inside the run's instance at the end of `way` (DcWipeRules::OnRisen): leave, hold, rejoin or the wipe.
    void Risen(DcWipeRecovery const& way, Map* map, uint32 now);
    // The party goes to its door as the run's last leg, or without a door each member on its own way; the run ends
    // `failed short_handed`.
    void LeaveShortHanded();
};

#endif
