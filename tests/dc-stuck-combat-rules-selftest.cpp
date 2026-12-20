/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of a fight that never ends (src/Ai/Dungeon/DungeonClear/Util/DcStuckCombatRules.h, dungeons
// WD17): a boss that already fights the party is engaged whatever the readiness gates say, and the force-clears of
// one point are bounded by a count that writes one `stuck combat` row. The invariant: no boss and no combat flag holds
// a party at one point for more than a bounded number of steps; every wait ends in the engage or a `stuck` row. Run
// by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcStuckCombatRules.h"

namespace
{
int passed = 0;
int failed = 0;

void Check(bool ok, std::string const& what)
{
    if (ok)
        ++passed;
    else
    {
        ++failed;
        std::cout << "FAIL: " << what << "\n";
    }
}

using namespace DcStuckCombatRules;
}  // namespace

int main()
{
    // Who fights the party: alive, in combat, its victim a member or a member's pet.
    Check(BossFightsParty(true, true, true), "fights: alive, in combat, a member its victim");
    Check(!BossFightsParty(true, true, false), "not: in combat with someone else");
    Check(!BossFightsParty(true, false, false), "not: idle at its spawn");
    Check(!BossFightsParty(false, true, true), "not: dead");

    // The at-boss gate: ready engages as before; an unready party waits only while the boss does not fight it.
    Check(EngageAtBoss(false, true), "ready, boss idle -> engage (the planned pull)");
    Check(!EngageAtBoss(false, false), "not ready, boss idle -> hold (rest, rez, loot)");
    Check(EngageAtBoss(true, false), "not ready, boss fights the party -> engage");
    Check(EngageAtBoss(true, true), "ready, boss fights the party -> engage");

    // The WD17-i sequence: a member dead with no rezzer (the rez holds the run until the fight ends), the boss at its
    // spawn engaging members every few ticks between their force-clears. The old gate held for ever; the rule
    // engages at the first tick the boss fights the party.
    {
        bool const fights[] = {false, false, true, false, true, true};
        int engagedAt = -1;
        int const ticks = static_cast<int>(sizeof(fights) / sizeof(fights[0]));
        for (int t = 0; t < ticks && engagedAt < 0; ++t)
            if (EngageAtBoss(BossFightsParty(true, fights[t], fights[t]), /*partyReady*/ false))
                engagedAt = t;
        Check(engagedAt == 2, "unready party: engaged at the boss's first fight, tick " + std::to_string(engagedAt));
    }

    // The force-clear count: 14 clears at one point (WD17-i) write one row, at the bound.
    {
        ForceClears c;
        int rows = 0;
        int rowAt = 0;
        for (int i = 1; i <= 14; ++i)
            if (NoteForceClear(c, 200000))
            {
                ++rows;
                rowAt = i;
            }
        Check(rows == 1, "14 clears at one point -> one row, got " + std::to_string(rows));
        Check(rowAt == kForceClearBound, "the row at the bound's clear, got " + std::to_string(rowAt));
        Check(c.count == 14 && c.written, "the count keeps counting after the row");
    }

    // Below the bound: no row; a single phantom flag cleared once or twice is the hatch doing its job.
    {
        ForceClears c;
        Check(!NoteForceClear(c, 100000) && !NoteForceClear(c, 100000), "two clears at one point -> no row");
    }

    // A new point (a boss down in between) starts its own count and may write its own row.
    {
        ForceClears c;
        NoteForceClear(c, 100000);
        NoteForceClear(c, 100000);
        Check(!NoteForceClear(c, 200000), "a new point re-arms: its first clear writes nothing");
        Check(!NoteForceClear(c, 200000) && NoteForceClear(c, 200000), "the new point's third clear writes its row");
        Check(!NoteForceClear(c, 200000), "and only one row per point");
    }

    // Point 0 (before the first boss) is a point like any other: the first clear there arms it.
    {
        ForceClears c;
        Check(!NoteForceClear(c, 0) && !NoteForceClear(c, 0) && NoteForceClear(c, 0), "point 0: row at the third");
    }

    // A custom bound of 1: the first clear writes the row.
    {
        ForceClears c;
        Check(NoteForceClear(c, 300000, 1) && !NoteForceClear(c, 300000, 1), "bound 1: the first clear writes");
    }

    // The count saturates instead of wrapping to 0 (which would re-arm nothing but must stay readable).
    {
        ForceClears c;
        for (int i = 0; i < 300; ++i)
            NoteForceClear(c, 400000);
        Check(c.count == UINT8_MAX && c.written, "the count saturates at 255");
    }

    // The reach rule (WD17-ii): a complete route is walked; an incomplete one is fought from its end only when the
    // creature already fights the party, holds its spot and stands within the bound of the route's end.
    Check(ReachOf(true, true, 0.0f, false, false) == Reach::Walk, "reach: a complete route is walked");
    Check(ReachOf(true, true, 30.0f, true, true) == Reach::Walk, "reach: complete wins over the route's end");
    Check(ReachOf(false, false, 1.0f, true, true) == Reach::None, "reach: no route at all is out of reach");
    Check(ReachOf(true, false, 3.9f, true, true) == Reach::FromRouteEnd,
          "reach: a boss 3.9 yd beyond the route's end fighting the party is fought from there");
    Check(ReachOf(true, false, kRouteEndReach, true, true) == Reach::FromRouteEnd, "reach: the bound is inclusive");
    Check(ReachOf(true, false, kRouteEndReach + 0.1f, true, true) == Reach::None, "reach: past the bound is out");
    Check(ReachOf(true, false, 3.9f, false, true) == Reach::None,
          "reach: a creature not fighting the party is not chosen from the route's end");
    Check(ReachOf(true, false, 3.9f, true, false) == Reach::None,
          "reach: a creature that moves (closes or flees) is not fought from the route's end");
    Check(ReachOf(true, false, -1.0f, true, true) == Reach::None, "reach: an unknown end distance is out");

    // Which route is the route toward the creature (WD17-ii fix round 3): the direct one when it reaches it, else the
    // complete route to the walkable point nearest it. DM east: the boss stands a step off the floor's edge, the
    // direct probe finds no floor at its spot (no route at all), the route to the nearest floor ends 3.9 yd from it.
    {
        Route const none{false, false, -1.0f};
        Route const direct{true, true, 0.5f};
        Route const nearest{true, true, 3.9f};
        Route const r = RouteToward(none, nearest);
        Check(r.found && !r.complete && r.endToTarget == 3.9f,
              "route: no direct route -> the route to the nearest floor");
        Check(ReachOf(r.found, r.complete, r.endToTarget, true, true) == Reach::FromRouteEnd,
              "route: the boss off the floor's edge that fights the party is fought from the nearest floor");
        Check(ReachOf(r.found, r.complete, r.endToTarget, false, true) == Reach::None,
              "route: the same boss not fighting the party stays out of reach");
        Route const d = RouteToward(direct, nearest);
        Check(d.complete && d.endToTarget == 0.5f, "route: a direct route that reaches the creature wins");
        Route const shortDirect{true, false, 6.0f};
        Route const s = RouteToward(shortDirect, nearest);
        Check(s.found && !s.complete && s.endToTarget == 3.9f,
              "route: a route stopping short gives way to the nearest");
        Route const c = RouteToward(none, Route{true, true, 1.5f});
        Check(c.found && !c.complete && ReachOf(c.found, c.complete, c.endToTarget, true, true) == Reach::FromRouteEnd,
              "route: a stand spot in contact is fought from, not walked past (the walk to the creature failed)");
        Check(!RouteToward(none, Route{true, false, 3.9f}).found,
              "route: an incomplete route to the nearest floor is no route");
        Check(!RouteToward(none, none).found, "route: no route anywhere is no route");
        Check(ReachOf(RouteToward(none, Route{true, true, 9.0f}).found, false, 9.0f, true, true) == Reach::None,
              "route: the nearest floor past the bound is out of reach");
    }

    // The stand spot (WD17-ii round 4): searched once per boss, read by every consumer for that boss only. DM east:
    // every stock probe is NOPATH, the module's corridor ends 2.7 to 7 yd from the boss.
    {
        StandSpot spot;
        uint64_t const boss = 447;
        Check(StandSpotDue(spot, boss), "spot: a boss with no search yet is due");
        Check(!StandSpotDue(spot, 0), "spot: no boss, no search");
        spot.boss = boss;
        Check(!StandSpotDue(spot, boss), "spot: a failed search stands for its boss (no search per tick)");
        Check(!RouteToStandSpot(spot, boss, 2.7f).found, "spot: a failed search is no route");
        spot.found = true;
        Check(!StandSpotDue(spot, boss), "spot: a found spot stands for its boss");
        Check(StandSpotDue(spot, 448), "spot: the next boss searches again");
        Check(!RouteToStandSpot(spot, 448, 2.7f).found, "spot: another creature does not read this boss's spot");
        Check(!RouteToStandSpot(spot, boss, -1.0f).found, "spot: an unknown distance is no route");
        Route const none{false, false, -1.0f};
        Route const r = RouteToward(none, RouteToStandSpot(spot, boss, 2.7f));
        Check(r.found && !r.complete && r.endToTarget == 2.7f, "spot: no stock route -> the route to the stand spot");
        Check(ReachOf(r.found, r.complete, r.endToTarget, true, true) == Reach::FromRouteEnd,
              "spot: the boss fighting the party is fought from the stand spot");
        Check(ReachOf(r.found, r.complete, r.endToTarget, false, true) == Reach::None,
              "spot: a boss not fighting the party is not chosen from the stand spot");
        Route const far = RouteToward(none, RouteToStandSpot(spot, boss, 7.1f));
        Check(ReachOf(far.found, far.complete, far.endToTarget, true, true) == Reach::FromRouteEnd,
              "spot: 7.1 yd is within the bound");
        Route const past = RouteToward(none, RouteToStandSpot(spot, boss, kRouteEndReach + 1.0f));
        Check(ReachOf(past.found, past.complete, past.endToTarget, true, true) == Reach::None,
              "spot: a spot past the bound leaves the boss out of reach");
        Check(RouteToward(Route{true, true, 0.5f}, RouteToStandSpot(spot, boss, 2.7f)).complete,
              "spot: a stock route that reaches the boss wins over the spot");
    }

    std::cout << "dc-stuck-combat-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
