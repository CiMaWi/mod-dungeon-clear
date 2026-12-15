/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSTUCKCOMBATRULES_H
#define _PLAYERBOT_DCSTUCKCOMBATRULES_H

#include <cstdint>

// A fight that never ends (dungeons WD17), game-free so a selftest proves it
// (tests/dc-stuck-combat-rules-selftest.cpp).
//
// The shape it answers: the tank parks within engage range of the next boss and waits for the party to be ready
// ("holding for at-boss"), while the boss, standing at its spawn, already fights members at range. The pull planner
// leaves a boss to the at-boss path, the at-boss path waits for the between-pulls gate, the gate waits for the fight's
// end (a dead member's rez, a member out of range, low mana), and a member's phantom-combat hatch force-clears its
// combat every StuckCombatTimeout while the boss picks it up again. Nothing ended it (DM east, WD17-i).
//
// Two rules:
// - EngageAtBoss: a boss that already fights the party is taken at once; the readiness gates wait only for a pull
//   that has not started. Its "fights the party" is BossFightsParty: alive, in combat, and its victim a party member
//   or a member's pet.
// - NoteForceClear: the force-clears at one point of the run are counted; the count's bound writes one `stuck combat`
//   row with the point (DcRunRowRules::Stuck::Combat), so the nights see where combat is cleared again and again. The
//   hatch itself goes on clearing: it is what lets a member out of a phantom flag, and the run goes on.
// - ReachOf: the one reach rule for a creature the party fights (WD17-ii). The route to it is walked when it is
//   complete; when it is not, but its walkable end lies within kRouteEndReach of a creature that already fights the
//   party and holds its spot (does not close to melee), the party fights it from the route's end: the tank stands
//   there and engages (the at-boss path), its combat is a fight and not a phantom flag (the force-clear), and a
//   member closes on the route's end, not on a spot it has no route to (the members' assist). Anything else is out
//   of reach, as before. RouteToward says which route that is: a creature standing a step off the floor's edge has
//   no floor within the pathfinder's search at its own spot, so the direct route is not found at all; the route to
//   the walkable point nearest it is then the route toward it (DM east, WD17-ii fix round 3).
namespace DcStuckCombatRules
{
    // How far beyond the walkable end of the route a creature may stand and still be fought from there: melee reach
    // of a large creature plus the shallow step below a floor's edge; ranged members reach it in any case.
    constexpr float kRouteEndReach = 8.0f;

    // A route ending within this of the creature reaches it (the stock generator's own contact distance).
    constexpr float kContact = 2.0f;

    // A pathfinder's answer for one route: `found` any walkable route, `complete` it ends at its goal, `endToTarget`
    // yards from its walkable end to the creature (negative: unknown).
    struct Route
    {
        bool found = false;
        bool complete = false;
        float endToTarget = -1.0f;
    };

    // The route toward a creature, ReachOf's first three inputs. The direct route counts when it reaches the creature.
    // When it does not, the complete route to the walkable point nearest the creature (`toNearest`, searched within
    // kRouteEndReach of it) is the route toward it: found, ending at that point, complete only when that point is in
    // contact. Without one the direct answer stands.
    inline Route RouteToward(Route direct, Route toNearest)
    {
        if (direct.found && direct.complete)
            return direct;
        if (toNearest.found && toNearest.complete && toNearest.endToTarget >= 0.0f)
            return Route{true, toNearest.endToTarget <= kContact, toNearest.endToTarget};
        return direct;
    }

    enum class Reach : uint8_t
    {
        Walk,           // a complete route: walk to it
        FromRouteEnd,   // fight it from the route's end
        None            // out of reach
    };

    // `routeFound`: the pathfinder found any walkable route toward the creature; `routeComplete`: it ends at the
    // creature; `endToTarget`: yards from the route's walkable end to the creature; `fightsParty`: its victim is a
    // party member or a member's pet; `holdsItsSpot`: it does not move (it fights from where it stands).
    inline Reach ReachOf(bool routeFound, bool routeComplete, float endToTarget, bool fightsParty, bool holdsItsSpot,
                         float bound = kRouteEndReach)
    {
        if (!routeFound)
            return Reach::None;
        if (routeComplete)
            return Reach::Walk;
        if (fightsParty && holdsItsSpot && endToTarget >= 0.0f && endToTarget <= bound)
            return Reach::FromRouteEnd;
        return Reach::None;
    }

    // Force-clears at one point before the `stuck combat` row: three clears of at least StuckCombatTimeout each.
    constexpr uint8_t kForceClearBound = 3;

    // Does the next boss already fight the party?
    inline bool BossFightsParty(bool bossAlive, bool bossInCombat, bool victimInParty)
    {
        return bossAlive && bossInCombat && victimInParty;
    }

    // The at-boss gate's last test, once the tank stands at the boss (range, floor, doors and route hops passed):
    // engage when the boss already fights the party, else when the party is ready (`partyReady`: the dungeon's
    // between-pulls gate; a raid's rez and muster gates).
    inline bool EngageAtBoss(bool bossFightsParty, bool partyReady) { return bossFightsParty || partyReady; }

    // The force-clears of one run, counted at its point (DcActionShared::RunPoint); kept on the run's owner.
    struct ForceClears
    {
        bool any = false;       // a clear was counted since the run's start
        uint32_t point = 0;     // the point the count belongs to
        uint8_t count = 0;      // clears at that point (saturates)
        bool written = false;   // the point's `stuck combat` row was written
    };

    // One force-clear at `point`. A new point starts its own count. True exactly once per point: at the clear that
    // reaches `bound`, when the row is due.
    inline bool NoteForceClear(ForceClears& c, uint32_t point, uint8_t bound = kForceClearBound)
    {
        if (!c.any || c.point != point)
        {
            c = ForceClears{};
            c.any = true;
            c.point = point;
        }
        if (c.count < UINT8_MAX)
            ++c.count;
        if (c.written || c.count < bound)
            return false;
        c.written = true;
        return true;
    }
}  // namespace DcStuckCombatRules

#endif
