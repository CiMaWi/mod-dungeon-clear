/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWALKOUTRULES_H
#define _PLAYERBOT_DCWALKOUTRULES_H

#include <cstdint>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcExitRules.h"

// The party's way out after a finished run (dungeons WD25-i, WD.39): a finished all-bot party leaves as one group.
// The leader chooses the door once; the run does not end at its last boss but goes on to that door as its last leg,
// with the run's own clearing, camps, rez and wipe rules (the anchor is a travel objective at the door's route end),
// and ends `done` there. At the door every member steps out by the leader's door (DcExitRules' walk, now a few
// yards); a member that dies on its way and releases outside writes `leave released`. The group's dissolve outside
// waits until no member is inside or fighting (mod-playerbots GroupPurposeMgr::EndHeldRuns). The choices are made
// here, pinned by tests/dc-walk-out-rules-selftest.cpp (with generated orderings of a party's way out).
namespace DcWalkOutRules
{
    // The way out's anchor: a travel objective NextDungeonBossValue returns on the run's owner while the party walks
    // out. No creature has this entry; DcObjectiveArriveAction latches it into ClearedAnchors on arrival.
    inline constexpr uint32_t kAnchorEntry = 0xFFFFFF00u;
    // The anchor is the route's end in front of the door; the members' own walk covers the last yards.
    inline constexpr float kArriveYd = 10.0f;
    // Doors the leader's choice builds routes to, nearest (straight line) first: as the members' walk did.
    inline constexpr uint32_t kDoorsTried = 2;

    // The driver's routes reach no door (a spot the mesh joins badly): the doors' routes from each living member in
    // turn, until one reaches a door.
    inline bool AsksMembers(uint32_t doorSoFar) { return doorSoFar == 0; }

    struct Door
    {
        uint32_t trigger = 0;
        bool complete = false;  // the route reaches the door
        float routeYd = 0.0f;
    };

    // The leader's one choice: the shortest complete route among the doors tried. None complete: 0, the party has no
    // way out of its own (each member leaves as before: DcExitRules).
    inline uint32_t ChooseDoor(std::vector<Door> const& doors)
    {
        uint32_t best = 0;
        float bestYd = 0.0f;
        for (Door const& d : doors)
            if (d.complete && d.trigger && (!best || d.routeYd < bestYd))
            {
                best = d.trigger;
                bestYd = d.routeYd;
            }
        return best;
    }

    // The run's way out, on the owner's run state (DcRunState::wayOut); Reset with the run.
    enum class Stage : uint8_t
    {
        NotStarted,
        Walking,  // the anchor is the run's target
        Ended,    // reached, or overdue: the run ends at its next all-cleared tick
    };

    struct Leg
    {
        Stage stage = Stage::NotStarted;
        uint32_t door = 0;  // the exit trigger
        float x = 0.0f;     // the anchor: the route's end
        float y = 0.0f;
        float z = 0.0f;
        float routeYd = 0.0f;
        uint32_t sinceMs = 0;
        uint32_t budgetMs = 0;
    };

    // The leg's bound: every wait ends. Wider than a walk's (DcExitRules::WalkDeadlineMs) because the party clears
    // what stands on the way: a base for fights and a rest, plus a second per yard. Past it the run ends where the
    // party stands and each member leaves on its own (the old way, the stone first on a long walk).
    inline constexpr uint32_t kLegBaseMs = 300000;
    inline constexpr uint32_t kLegMsPerYd = 1000;

    inline uint32_t LegBudgetMs(float routeYd)
    {
        if (routeYd < 0.0f)
            routeYd = 0.0f;
        if (routeYd > 5000.0f)
            routeYd = 5000.0f;
        return kLegBaseMs + static_cast<uint32_t>(routeYd) * kLegMsPerYd;
    }

    // What the all-cleared tick does (DungeonClearDisableOnClearedAction). allBots: no player in the party (a player
    // decides when to leave). door: ChooseDoor's answer, asked only when AsksDoor says so (two path builds, once).
    enum class AtAllCleared : uint8_t
    {
        StartWayOut,
        Wait,  // the party is on its way out: the run does not end
        End,
    };

    inline bool AsksDoor(Stage stage, bool allBots) { return stage == Stage::NotStarted && allBots; }

    inline AtAllCleared OnAllCleared(Stage stage, bool allBots, uint32_t door)
    {
        if (stage == Stage::Walking)
            return AtAllCleared::Wait;
        if (stage == Stage::NotStarted && allBots && door)
            return AtAllCleared::StartWayOut;
        return AtAllCleared::End;
    }

    // The owner's next target while walking (NextDungeonBossValue): the anchor until it is latched or the bound
    // passes.
    enum class Target : uint8_t
    {
        None,  // not walking: the roster decides
        Anchor,
        Reached,
        Overdue,
    };

    inline Target OnNextTarget(Stage stage, bool anchorLatched, uint32_t elapsedMs, uint32_t budgetMs)
    {
        if (stage != Stage::Walking)
            return Target::None;
        if (anchorLatched)
            return Target::Reached;
        if (elapsedMs > budgetMs)
            return Target::Overdue;
        return Target::Anchor;
    }

    // A member's door: the leader's choice when the run made one, else the member's own nearest (DcExitRules' walk).
    inline uint32_t MemberDoor(uint32_t runDoor, uint32_t ownNearest) { return runDoor ? runDoor : ownNearest; }

    // The leave action ticks for a living member only; a dead member keeps its way out, so the strip writes its row
    // when its ghost is released outside.
    inline bool LeaveTicks(bool hasExit, bool alive) { return hasExit && alive; }

    // The strip's `leave` row once the member is off the run's map: its way when alive, `leave released` when it
    // died on the way and its ghost was released outside. Alive with no way of its own: none.
    inline char const* LeaveRowWord(DcExitRules::Way way, bool alive)
    {
        return alive ? DcExitRules::LeaveWord(way) : "leave released";
    }
}

#endif
