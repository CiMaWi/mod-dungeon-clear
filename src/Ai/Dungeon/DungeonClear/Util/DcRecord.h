/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DUNGEONCLEAR_DCRECORD_H
#define _DUNGEONCLEAR_DCRECORD_H

#include <memory>
#include <vector>

#include "Ai/Dungeon/DungeonClear/DcRunState.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"
#include "DataMap.h"
#include "Define.h"

class Map;

// The record of a run, kept with its instance, in two halves. Inside: the run itself, for the bots of the instance's
// map thread and the world thread between updates. Away: the members that are not in the instance, one
// DcWipeRules::AwayRecord per instance (dungeons-4 WJ1a), for any thread behind one lock: a member writes its own row
// on whatever map it is, a reader takes a copy, so nobody reads another bot's state across maps. The away half is
// listed by instance id, so a thread outside reaches it without the instance's Map; it may exist before the record
// does. `group`: the group's GUID counter (0, no group: nothing is written or found); an away half of another group in
// a reused instance does not count. A record goes with its instance, its away half is emptied with its group.
namespace DcRecord
{
    struct Instance : public DataMap::Base
    {
        // Inside, not yet read or written: the run still lives on its driver's bot
        DcRunState run;
        uint32 driver = 0;  // GUID counter, 0: none

        // Away. The pointer: set once, by the thread that makes the record. What it points at: under the lock
        std::shared_ptr<DcWipeRules::AwayRecord> away;
    };

    // The instance's record, made when it has none. `map`: an instance, on its map thread (or the world thread between
    // updates)
    Instance& On(Map* map);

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
