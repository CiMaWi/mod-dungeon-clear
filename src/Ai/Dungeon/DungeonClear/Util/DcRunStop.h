/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCRUNSTOP_H
#define _PLAYERBOT_DCRUNSTOP_H

#include <string>
#include <unordered_set>
#include <vector>

#include "Define.h"

class AiObjectContext;
class Player;
class PlayerbotAI;
struct DcRunState;

namespace DcStopRules
{
    struct Progress;
}

// The driver at a server stop (dungeons WD9d, plan section 3.8.3): the hooks mod-playerbots' DungeonRunMgr calls on
// the world thread (facts, hold, unhold, export, resume, release), and the drain's reading of "a sequence in
// progress". The progress text and its rules are Util/DcStopRules.h; the drain's pause is the "dungeon clear drain"
// trigger and action. A hook finds its run through the asker's dungeon purpose: the member bot whose run is enabled
// owns it.
namespace DcRunStop
{
    // The pause reason of a run the drain holds (the status panel's text, and how unhold tells its pause from another)
    inline constexpr char const* DRAIN_REASON = "the server is stopping";

    // The pause reason of a run the party's person holds (groups-3 GC14)
    inline constexpr char const* HOLD_REASON = "you asked to wait or go first";

    // The run of `leader` is held: by its person, or because the leader itself was told to "wait here"
    bool Held(Player* leader, DcRunState const& run);

    // The run stands by a hold, which is lifted: it goes on
    bool HoldLifted(Player* leader, DcRunState const& run);

    // World thread, once a second, a started run of a dungeon purpose: the person's hold goes onto the run of
    // `asker`'s party, or off it. True once per pause at a door the driver cannot open, when `tellsPerson`:
    // the person is told. Not while the person goes first: the driver goes nowhere then.
    bool SetHeld(uint32 asker, bool held, bool tellsPerson);

    // World thread (groups-3 GC18): the run of `asker`'s party with a person is over without its driver's end. `done`:
    // the person went first and the last boss is down; else the person gave it up. Nothing without a running run.
    void EndForPerson(uint32 asker, bool done);

    // World thread, once a second while the party of `asker` leaves behind its person: every living member bot on
    // `map` gets its way out, once (`handed`: the guids that have it). The first call chooses the party's door; a
    // member raised or back later takes the same one.
    void WalkOut(uint32 asker, uint32 map, std::unordered_set<uint32>& handed);

    // The sequence a stop waits for on the run `owner` drives, as a short name ("event <id>", "conditional <id>",
    // "wipe", "rez"); empty when none is in progress: a started persistent anchored event, a conditional event past
    // its first step whose condition still holds, a wipe's recovery, a resurrection the run holds for.
    // `withMembers` also reads the members' own wipe recovery (world thread only: they may stand on other maps).
    // `run`: the run it drives.
    std::string SequenceOf(Player* owner, PlayerbotAI* ownerAI, DcRunState const& run, bool withMembers);

    // The latch keys of `mapId`'s steps flagged to redo after a reload (DungeonEvent::redoAfterReload): an anchored
    // event's objective entry from `context`'s roster, a conditional event's synthetic key.
    std::vector<uint32> RedoKeys(AiObjectContext* context, uint32 mapId);

    // The run's progress as its driver holds it (`context`), and back into the values of a driver that goes on with it:
    // after a server stop, or in another's place (DcActionShared::TakeRunOver). The run's own counts are not put back.
    DcStopRules::Progress NoteOf(AiObjectContext* context, DcRunState const& run);
    void PutPlaces(AiObjectContext* context, DcStopRules::Progress const& progress);

    // World thread, every world tick: each running run's party fight (DcRunState::fight), and its `fight boss|pull`
    // row on the run's owner when no member on the run's map is in combat any more (dungeons WD9d, plan section
    // 3.8.2 choice 1: the stop limit is read from these lengths). A handful of compares per running run.
    void NoteFights();

    // At startup (world thread, before the first world update): the hooks go to DungeonRunMgr. Idempotent.
    void Register();
}  // namespace DcRunStop

#endif  // _PLAYERBOT_DCRUNSTOP_H
