/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCDEATHWATCH_H
#define _PLAYERBOT_DCDEATHWATCH_H

#include <string>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"

// The killing blow of each member of a running test run (`.dc test`), taken where it falls: the run's own monitor
// samples once a second, when neither the spell nor what the victim was doing can be read any more. The hooks run on
// the victim's map thread; the run takes the answer on the world thread.
namespace DcDeathWatch
{
    struct Death
    {
        std::string killer;          // "" when nobody dealt the blow (a fall, lava)
        uint32 killerEntry = 0;      // 0 unless a creature
        uint32 spellId = 0;          // 0 for a plain swing, or where the core names no spell
        std::string spell;
        std::string blow;            // "melee" | "spell" | "periodic" | "environment" | "other"
        std::string victimAction;    // the last action the victim's engine executed; "" for no bot
    };

    void Watch(std::vector<ObjectGuid> const& members);
    void Forget(std::vector<ObjectGuid> const& members);
    // The member's last death since the previous Take; false when none was seen.
    bool Take(ObjectGuid member, Death& out);

    // Registers the script with the hooks (AddSC_dungeon_clear_module).
    void AddScript();
}

#endif  // _PLAYERBOT_DCDEATHWATCH_H
