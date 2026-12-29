/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DUNGEONCLEAR_DCRECORD_H
#define _DUNGEONCLEAR_DCRECORD_H

#include <memory>
#include <vector>

#include "Ai/Dungeon/DungeonClear/DcRunState.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRecordRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcStopRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"
#include "DataMap.h"
#include "Define.h"

class Map;
class Player;
class PlayerbotAI;

// The record of a run, kept with its instance, in two halves. Inside: the run itself, for the bots of the instance's
// map thread and the world thread between updates. Away: the driver's name, what it knows of its run while it is
// outside, and the members that are not in the instance (dungeons-4 WJ1a), for any thread behind one lock: a member
// writes its own row on whatever map it is, a reader takes a copy, so nobody reads another bot's state across maps.
// The away half is listed by instance id, so a thread outside reaches it without the instance's Map; it may exist
// before the record does. `group`: the group's GUID counter (0, no group: nothing is written or found); rows of
// another group in a reused instance do not count. A record goes with its instance, its rows go with their group.
namespace DcRecord
{
    struct Instance : public DataMap::Base
    {
        DcRunState run;  // read through DcRun::Of, by the driver only

        // What the last driver knew of the places as it left the map (DcRunStop::NoteOf), for the tank that takes the
        // run over. The map's thread
        DcStopRules::Progress places;

        // The pointer: set once, by the thread that makes the record. What it points at: under the lock, but for the
        // atomics
        std::shared_ptr<DcRecordRules::AwayHalf> away;
    };

    struct SeatAccess;

    // A bot's place at the records, held by its run state's value (DungeonClearRunStateValue), so it goes with the
    // bot's AI: a driver that logs out leaves no name behind.
    class Seat
    {
    public:
        Seat() = default;
        ~Seat();
        Seat(Seat const&) = delete;
        Seat& operator=(Seat const&) = delete;

        // The run for its driver inside, for everybody else the bot's own switched-off state. The bot's own thread,
        // or that of its map
        DcRunState& Run(Player* bot);

        // The record of the instance the bot stands in, null outside one
        Instance* Here(Player* bot);

    private:
        friend struct SeatAccess;

        DcRunState own_;
        Instance* here_ = nullptr;  // a shortcut, dropped as the bot leaves the map
        std::shared_ptr<DcRecordRules::AwayHalf> drives_;  // of the run it drives, or drove last
        uint32 bot_ = 0;                                   // its GUID counter once it drove
        uint32 map_ = 0;                                   // the instance of drives_
        uint32 instance_ = 0;
        uint32 hereSinceMs_ = 0;  // getMSTime() of the first look at here_: since when the bot is inside
        bool drove_ = false;      // it began to drive, and has not switched off since (TakeLost)
    };

    // The instance's record, made when it has none. `map`: an instance, on its map thread (or the world thread between
    // updates)
    Instance& On(Map* map);

    // The bot begins to drive the run of the instance it stands in; its own state becomes the run's
    void Drive(PlayerbotAI* botAI);

    // The living or dead driver on the bot's map, of its group; null when there is no run or its driver is outside
    Player* DriverHere(Player* bot);

    // The run of the bot's party in the instance the bot stands in: its driver stands there too, or is on its way back.
    // Null otherwise. For the instance's map thread; one locked look while the driver is outside
    DcRunState* RunHere(Player* bot);

    // The driver of the bot's run is outside and not coming: whoever rises now finds no run
    bool DriverGone(Player* bot);

    // The same for a bot that stood inside as the driver was given up: it leaves (DcRecordRules::LostDriver)
    bool DriverLost(Player* bot);

    // What the bot knows of the run it drives, wherever it is; all off when it drives none. On the bot's own thread
    DcRecordRules::Facts FactsOf(PlayerbotAI* botAI);

    // The run the bot drives ends, wherever the bot is, and the bot's own state is reset. The facts before it. `left`:
    // because the bot left the instance
    DcRecordRules::Facts EndRun(PlayerbotAI* botAI, bool left);

    // The run of the instance ends while its driver is outside; `driver` gets the driver's GUID. On the map's thread
    DcRecordRules::Facts EndWithoutDriver(Map* map, ObjectGuid& driver);

    // The driver, a ghost outside, gives up its way back. True: a tank stands by inside, and the run waits for it; the
    // bot drives no run any more (its settings: DcActionShared::DropLostRun)
    bool PassOn(PlayerbotAI* botAI);

    // For a member inside while the run has no driver there: whether the driver passed the run on. `leads`: the bot is
    // the tank that would take it, so it is noted as standing by. On the map's thread
    bool IsPassedOn(Player* bot, bool leads);

    // The bot takes the run of its instance over as it stands; `places` gets what the last driver knew. False: nobody
    // passed it on
    bool TakeOver(PlayerbotAI* botAI, DcStopRules::Progress& places);

    // The map's thread wrote the run of a driver outside: what the driver knows of it is noted anew
    void NoteInside(Map* map);

    // The bot drove a run that went on or ended without it (another tank took it over, the party's last wipe) and has
    // not switched off since. True once
    bool TakeLost(PlayerbotAI* botAI);

    // The run the bot drives rests until the party is back (DcRunState::BeginWipeHold); its driver may be outside
    void Hold(PlayerbotAI* botAI, uint32 point, uint32 sinceMs);

    // The run the bot drives wherever it is, else its own switched-off state. World thread between updates only
    DcRunState& Driven(PlayerbotAI* botAI);

    // The world thread wrote the run of a driver that may be outside: what the driver knows of it is noted anew
    void NoteDriven(PlayerbotAI* botAI);

    // The members begin their way back to the instance; `owner`: the run's owner when it is one of them, else 0.
    // Makes the record (On)
    void SetOut(Map* map, uint32 group, std::vector<uint32> const& members, uint32 owner, uint32 now);

    // The member's way back ended: Back or GaveUp
    void Settle(uint32 instanceId, uint32 group, uint32 member, DcWipeRules::Away state);

    // Makes the record (On)
    void RunBegins(Map* map, uint32 group);
    // `ownerLeftMs`: getMSTime() when the run ended because its owner left the instance, else 0
    void RunOver(uint32 instanceId, uint32 group, uint32 ownerLeftMs);

    // A copy. Take `now` after it: a row may have been written since an earlier look at the clock
    DcWipeRules::AwayRecord AwayOf(uint32 instanceId, uint32 group);
}

#endif
