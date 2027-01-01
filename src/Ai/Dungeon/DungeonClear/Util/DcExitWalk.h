/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCEXITWALK_H
#define _PLAYERBOT_DCEXITWALK_H

#include "Define.h"

#include "Ai/Dungeon/DungeonClear/DcApproachState.h"
#include "Ai/Dungeon/DungeonClear/Util/ChunkedPathfinder.h"
#include "Ai/Dungeon/DungeonClear/Util/DcExitRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcProgressWatchdog.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonPathFollower.h"

// One member's way out of the instance after a finished run (dungeons WD3a), held by DcOwnState::exit. The member's
// own route and glide state, apart from the run's long-path values, so leaving shares nothing with a later run.
struct DcExitWalk
{
    uint32 map = 0;         // the run's map: the leave row's map, and the map the member must still be on
    uint32 instanceId = 0;  // the run's instance: a member in another instance drops the state
    uint32 sinceMs = 0;     // when the run's end handed it the way out

    DcExitRules::Way way = DcExitRules::Way::None;
    uint32 runDoor = 0;        // the door the leader chose for the party (DcWalkOutRules::MemberDoor; 0: none)
    uint32 triggerId = 0;      // the exit trigger it walks to (0: none on the map)
    float walkYd = 0.0f;       // the route's length at the decision
    uint32 walkStartMs = 0;    // getMSTime() the walk (or its retry after a failed hearth) began
    uint32 walkBudgetMs = 0;   // DcExitRules::WalkDeadlineMs: past it the walk is overdue
    uint32 triggerSentMs = 0;  // getMSTime() of the last trigger report (0: none)
    bool walkOverdue = false;
    uint32 hearthTries = 0;
    uint32 hearthCastMs = 0;       // getMSTime() of the cast in flight (0: none)
    uint32 hearthBusySinceMs = 0;  // getMSTime() the stone was first found busy (0: not waiting)
    uint32 routeBuilds = 0;
    // The member fought (or another action held it) since the route was built: a route lost then spends no build
    // (DcExitRules::SpendsRouteBuild). lastTickMs: the leave action's last tick, its gap is the fight.
    bool foughtSinceBuild = false;
    uint32 lastTickMs = 0;
    DcExitRules::Held held;  // a fight that holds it in, and nobody strikes it
    uint32 finderTries = 0;
    uint32 finderSentMs = 0;  // getMSTime() of the finder port asked for (0: none)

    ChunkedPathfinder::Result path;
    DungeonFollowerState follower;
    DcApproachState appr;
    DcProgressWatchdog wedgeWatch;
};

#endif
