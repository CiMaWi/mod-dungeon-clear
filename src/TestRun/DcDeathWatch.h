/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCDEATHWATCH_H
#define _PLAYERBOT_DCDEATHWATCH_H

#include <vector>

#include "Define.h"
#include "ObjectGuid.h"
#include "TestRun/DcDeathList.h"

// Every death of a running test run's members (`.dc test`) with its killing blow, taken where it falls: the run's own
// monitor samples once a second, when a member raised at once stands again and neither the spell nor what the victim
// was doing can be read any more. The hooks run on the victim's map thread; the run takes the deaths on the world
// thread.
namespace DcDeathWatch
{
    void Watch(std::vector<ObjectGuid> const& members);
    void Forget(std::vector<ObjectGuid> const& members);
    // The members' deaths on this map since the previous Take, in the order they fell.
    std::vector<Death> Take(std::vector<ObjectGuid> const& members, uint32 mapId);

    // Registers the script with the hooks (AddSC_dungeon_clear_module).
    void AddScript();
}

#endif  // _PLAYERBOT_DCDEATHWATCH_H
