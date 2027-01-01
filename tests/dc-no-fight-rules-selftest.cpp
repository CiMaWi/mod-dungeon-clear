/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the creature nobody can reach (src/Ai/Dungeon/DungeonClear/Util/DcNoFightRules.h, dungeons WF1b).
// Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcNoFightRules.h"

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

using namespace DcNoFightRules;

constexpr uint64_t G = 42;

// One look as the driver takes it: the routes are asked only when they are due.
bool Look(Memory& memory, Seen const& seen, bool route, uint32_t now, int* asked = nullptr)
{
    bool const due = RouteDue(memory, G, seen, now);
    if (due && asked)
        ++*asked;
    return Note(memory, G, seen, !due ? Route::NotAsked : (route ? Route::Some : Route::None), now);
}

Seen Evading()
{
    Seen seen;
    seen.evading = true;
    seen.inCombat = true;
    return seen;
}
}  // namespace

int main()
{
    // Evading where it stands, no route: no fight at the first look, and remembered when the party is out of combat.
    // Whom it strikes (a member, a pet) is no input: a pet as its victim changes nothing.
    {
        Memory memory;
        int asked = 0;
        Check(Look(memory, Evading(), false, 1000, &asked) && asked == 1, "evading, no route: no fight at once");
        Check(IsNoFight(memory, G) && AnyNoFight(memory), "the run remembers it");
        Check(Look(memory, Evading(), false, 1500, &asked) && asked == 1, "the routes are not asked every tick");
        Seen idle;
        Check(Look(memory, idle, false, 20000), "still no fight once nobody fights it");
        Seen again;
        again.inCombat = true;
        Check(Look(memory, again, false, 21000), "picked up again, not evading yet: no new fight");
        Check(Look(memory, Evading(), false, 22000), "and evading again");
    }
    // Evading and moving: it comes, or goes home.
    {
        Memory memory;
        Seen seen = Evading();
        seen.moving = true;
        Check(!RouteDue(memory, G, seen, 1000) && !Look(memory, seen, false, 1000), "evading and moving: a fight");
        Look(memory, Evading(), false, 2000);
        Check(!Look(memory, seen, false, 2500) && !IsNoFight(memory, G), "remembered, then it moves: a fight again");
        Check(Look(memory, Evading(), false, 3000), "it stands and evades again: asked at once");
    }
    // Let go, it goes home: that is no coming for the party.
    {
        Memory memory;
        Seen home = Evading();
        home.moving = true;
        home.goingHome = true;
        Check(!RouteDue(memory, G, home, 500) && !Look(memory, home, false, 500), "going home, not known: nothing");
        Look(memory, Evading(), false, 1000);
        Check(Look(memory, home, false, 1500) && IsNoFight(memory, G), "remembered, it goes home: still no fight");
    }
    // Evading with a route to it.
    {
        Memory memory;
        int asked = 0;
        Check(!Look(memory, Evading(), true, 1000, &asked), "evading, a member has a route: a fight");
        Look(memory, Evading(), true, 1500, &asked);
        Check(asked == 1, "a fight's routes are not asked every tick either");
        Check(Look(memory, Evading(), false, 1000 + kProbeMs, &asked) && asked == 2, "the route is gone: no fight");
        Seen idle;
        Check(!Look(memory, idle, true, 1000 + 2 * kProbeMs, &asked) && asked == 3,
              "remembered, then a member can reach it: a fight again");
    }
    // One that stops evading and fights on from its spot.
    {
        Memory memory;
        Look(memory, Evading(), false, 1000);
        Seen fights;
        fights.inCombat = true;
        Check(Look(memory, fights, false, 2000), "stops evading: not yet a fight");
        Look(memory, Evading(), false, 3000);
        Check(Look(memory, fights, false, 4000) && Look(memory, fights, false, 4000 + kFightsOnMs - 1),
              "evading in between starts the time anew");
        Check(!Look(memory, fights, false, 4000 + kFightsOnMs), "fights on without evading: a fight");
        Check(!Look(memory, fights, false, 60000), "and stays one while it does not evade");
        Check(Look(memory, Evading(), false, 70000), "until it evades again");
    }
    // Not evading: no reason to ask.
    {
        Memory memory;
        Seen fights;
        fights.inCombat = true;
        Check(!RouteDue(memory, G, fights, 1000) && !Look(memory, fights, false, 1000), "never evaded: a fight");
    }
    // A boss is the at-boss path's.
    {
        Memory memory;
        Seen boss = Evading();
        boss.boss = true;
        Check(!RouteDue(memory, G, boss, 1000) && !Look(memory, boss, false, 1000), "a boss is never judged");
    }
    // Hidden: a boss or creature the party cannot see or that is immune holds nobody, and is a fight as soon as it
    // comes out.
    for (bool const boss : {false, true})
    {
        Memory memory;
        Seen hidden;
        hidden.boss = boss;
        hidden.immune = true;
        Check(!RouteDue(memory, G, hidden, 1000) && Look(memory, hidden, true, 1000) && IsNoFight(memory, G),
              "immune: no fight at once, no route asked");
        hidden.immune = false;
        hidden.invisible = true;
        hidden.goingHome = true;
        Check(Look(memory, hidden, true, 1500), "invisible: no fight");
        Seen out;
        out.boss = boss;
        Check(!Look(memory, out, false, 2000) && !IsNoFight(memory, G), "it comes out: a fight in that look");
        Check(!Look(memory, out, false, 30000), "and stays one");
    }
    {
        Memory memory;
        Seen phase;
        phase.boss = true;
        phase.inCombat = true;
        phase.immune = true;
        Check(!Look(memory, phase, false, 1000), "a boss that fights is immune for a phase: left to its script");
        phase.boss = false;
        Check(Look(memory, phase, false, 1500), "a creature immune in the fight holds nobody");
    }
    // Lying and holding: a boss in its fight that nobody can select, that strikes nobody and does not move, while
    // nothing else fights the party.
    {
        Memory memory;
        int asked = 0;
        Seen lies;
        lies.boss = true;
        lies.inCombat = true;
        lies.immune = true;
        lies.unselectable = true;
        Check(!Look(memory, lies, false, 1000, &asked) && !Look(memory, lies, false, 1000 + kLyingMs - 1, &asked),
              "lying for less than its time: still its fight");
        Check(Look(memory, lies, false, 1000 + kLyingMs, &asked) && IsNoFight(memory, G) && asked == 0,
              "lying and holding: no fight, no route asked");
        Seen second = lies;
        second.othersFight = true;
        Check(!Look(memory, second, false, 62000) && !IsNoFight(memory, G), "a second enemy on the party: a fight");
        Check(!Look(memory, second, false, 62000 + kLyingMs), "and stays one while the second fights");
        Check(!Look(memory, lies, false, 130000) && Look(memory, lies, false, 130000 + kLyingMs),
              "alone again: the time starts anew");
        Seen up = lies;
        up.unselectable = false;
        Check(!Look(memory, up, false, 200000) && !IsNoFight(memory, G), "selectable again: a fight at once");
    }
    // A boss under a shield that casts or strikes, and one that moves, fight.
    {
        Seen shield;
        shield.boss = true;
        shield.inCombat = true;
        shield.unselectable = true;
        shield.acts = true;
        Seen walks = shield;
        walks.acts = false;
        walks.moving = true;
        for (Seen const& seen : {shield, walks})
        {
            Memory memory;
            Look(memory, seen, false, 1000);
            Check(!Look(memory, seen, false, 1000 + 2 * kLyingMs), "a boss under a shield that acts or moves: a fight");
        }
    }
    // A creature that lies without evading: the routes are never asked, not even once it is no fight.
    {
        Memory memory;
        int asked = 0;
        Seen lies;
        lies.inCombat = true;
        lies.unselectable = true;
        Look(memory, lies, false, 1000, &asked);
        Check(Look(memory, lies, false, 1000 + kLyingMs, &asked), "a lying creature that is no boss: no fight");
        Look(memory, lies, false, 1500 + kLyingMs, &asked);
        Check(asked == 0, "and no route is asked for it");
    }
    // The wait for rest.
    {
        Wait wait;
        Check(!WaitStep(wait, 500, false) && wait.sinceMs == 0, "nobody held: no wait");
        bool early = false;
        for (uint32_t now = 1000; now < 1000 + kWaitBoundMs; now += 1000)
            early = WaitStep(wait, now, true) || early;
        Check(!early && !wait.over, "inside the bound");
        Check(WaitStep(wait, 1000 + kWaitBoundMs, true) && wait.over, "the bound runs out once");
        Check(!WaitStep(wait, 2000 + kWaitBoundMs, true) && wait.over, "and stays over while held");
        Check(!WaitStep(wait, 2000 + kWaitBoundMs + kWaitGapMs, false) && !wait.over && !wait.sinceMs,
              "free long enough: over");
        WaitStep(wait, 200000, true);
        WaitStep(wait, 205000, false);
        WaitStep(wait, 206000, true);
        Check(wait.sinceMs == 200000, "let go for a moment: the same wait");
        WaitStep(wait, 206000 + kWaitGapMs, true);
        Check(wait.sinceMs == 206000 + kWaitGapMs, "gone on in between: a new wait");
    }
    // Who is asked in a raid of 40: the five nearest within reach of the question, however many stand there.
    {
        std::vector<float> yards;
        for (int i = 0; i < 40; ++i)
            yards.push_back(90.0f - 2.0f * i);  // the last is the nearest, 12 yd
        int searches = 0;
        std::size_t holder = yards.size();  // nobody has a route
        auto const reaches = [&](std::size_t i)
        {
            ++searches;
            return i == holder;
        };
        Check(AskNearest(yards, reaches) == Route::None && searches == 5, "40 members, no route: five asked");
        Check(ToAsk(yards) == std::vector<std::size_t>({39, 38, 37, 36, 35}), "the nearest first");
        Memory memory;
        Check(Note(memory, G, Evading(), AskNearest(yards, reaches), 1000), "their answer makes it no fight");
        searches = 0;
        holder = 35;
        Check(!Note(memory, G, Evading(), AskNearest(yards, reaches), 1000 + kProbeMs) && searches == 5,
              "the fifth nearest has a route: a fight again");
        searches = 0;
        holder = 0;
        Check(AskNearest(yards, reaches) == Route::None && searches == 5, "a route far down the raid is not searched");
        std::vector<float> const outside(40, kAskYards + 1.0f);
        searches = 0;
        Check(AskNearest(outside, reaches) == Route::NotAsked && searches == 0, "none near: nobody asks");
        Memory fresh;
        Check(!Note(fresh, G, Evading(), AskNearest(outside, reaches), 1000) && !Find(fresh, G),
              "none near: nothing is concluded");
    }
    // The place to rest.
    {
        Check(RestSpot({60.0f, 50.0f, 40.0f, 30.0f, 20.0f}, 20.0f) == 2, "the newest point clear of it");
        Check(RestSpot({60.0f, 50.0f}, kClearYards) == kNoSpot, "clear already: it rests where it stands");
        Check(RestSpot({28.0f, 31.0f, 24.0f, 20.0f}, 20.0f) == 1, "none clear: the farthest");
        Check(RestSpot({22.0f, 21.0f}, 20.0f) == kNoSpot, "none worth the walk");
        Check(RestSpot({}, 20.0f) == kNoSpot, "no way walked yet");
    }
    std::cout << "dc-no-fight-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
