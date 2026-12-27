/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DUNGEONCLEAR_DCAWAYTABLE_H
#define _DUNGEONCLEAR_DCAWAYTABLE_H

#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"
#include "Define.h"

// The members that are away from their run's instance, one DcWipeRules::AwayRecord per instance (dungeons-4 WJ1a).
// Any thread, one lock: a member writes its own row on whatever map it is, a reader takes a copy, so nobody reads
// another bot's state across maps. `group`: the group's GUID counter (0, no group: nothing is written or found); a
// record of another group in a reused instance does not count. A record goes with its instance and with its group.
namespace DcAwayTable
{
    // The members begin their way back to the instance; `owner`: the run's owner when it is one of them, else 0
    void SetOut(uint32 instanceId, uint32 group, std::vector<uint32> const& members, uint32 owner, uint32 now);

    // The member's way back ended: Back or GaveUp
    void Settle(uint32 instanceId, uint32 group, uint32 member, DcWipeRules::Away state);

    void RunBegins(uint32 instanceId, uint32 group);
    // `ownerLeftMs`: getMSTime() when the run ended because its owner left the instance, else 0
    void RunOver(uint32 instanceId, uint32 group, uint32 ownerLeftMs);

    // A copy. Take `now` after it: a row may have been written since an earlier look at the clock
    DcWipeRules::AwayRecord Of(uint32 instanceId, uint32 group);
}

#endif
