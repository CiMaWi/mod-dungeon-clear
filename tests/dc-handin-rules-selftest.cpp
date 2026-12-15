/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the rule for quests handed in during a run (src/Ai/Dungeon/DungeonClear/Util/DcHandInRules.h,
// dungeons WD28): none held picks none, the nearest living ender within the bound goes first, an ender off the route
// or dead is never picked, a member handing in picks no second quest, the party waits only while a quest is picked and
// never past the wait from the point's first pick, a new point starts afresh. Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcHandInRules.h"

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

DcHandInRules::Candidate Ender(uint32_t quest, float yards, bool alive = true, uint64_t ender = 0)
{
    DcHandInRules::Candidate candidate;
    candidate.quest = quest;
    candidate.ender = ender ? ender : quest * 10;
    candidate.yards = yards;
    candidate.alive = alive;
    return candidate;
}
}  // namespace

int main()
{
    using DcHandInRules::Act;
    using DcHandInRules::Plan;
    float const bound = 40.0f;      // DungeonClear.HandInBoundYards' default
    uint32_t const wait = 30000;    // DungeonClear.HandInWaitSeconds' default, in ms

    // The pick alone.
    Check(DcHandInRules::Pick({}, bound) == -1, "none held: no pick");
    Check(DcHandInRules::Pick({Ender(1, 12.0f)}, bound) == 0, "one within the bound: it");
    Check(DcHandInRules::Pick({Ender(1, 30.0f), Ender(2, 8.0f)}, bound) == 1, "two within the bound: the nearer");
    Check(DcHandInRules::Pick({Ender(1, bound + 0.5f)}, bound) == -1, "off the route (beyond the bound): none");
    Check(DcHandInRules::Pick({Ender(1, bound)}, bound) == 0, "at the bound: picked");
    Check(DcHandInRules::Pick({Ender(1, 5.0f, false)}, bound) == -1, "a dead ender: none");
    Check(DcHandInRules::Pick({Ender(1, 5.0f, false), Ender(2, 20.0f)}, bound) == 1, "a dead nearer: the living one");

    // A member with nothing to hand in: no pick, no wait (the party waits for nothing).
    Plan empty;
    DcHandInRules::Begin(empty, 7, {});
    Check(DcHandInRules::Next(empty, bound, 1000, wait) == 0, "an empty list: nothing next");
    Check(!DcHandInRules::Waiting(empty, 1000, wait), "an empty list: the party does not wait");
    Check(!empty.window, "an empty list opens no window");

    // A member whose only ender lies off the route: its quest stays held, nobody waits.
    Plan far;
    DcHandInRules::Begin(far, 7, {Ender(5, 90.0f)});
    Check(DcHandInRules::Next(far, bound, 1000, wait) == 0, "off the route: nothing next");
    Check(!DcHandInRules::Waiting(far, 1000, wait), "off the route: the party does not wait");
    Check(far.list.size() == 1, "off the route: the quest stays in the list (held)");

    // Two quests within the bound: nearest first, one at a time, the second after the first ended.
    Plan two;
    DcHandInRules::Begin(two, 8, {Ender(1, 30.0f), Ender(2, 10.0f)});
    Check(DcHandInRules::Next(two, bound, 1000, wait) == 2, "two: the nearer first");
    Check(two.ender == 20 && two.pickMs == 1000, "the pick carries its ender and time");
    Check(DcHandInRules::Waiting(two, 1000, wait), "handing in: the party waits");
    Check(DcHandInRules::Next(two, bound, 2000, wait) == 2, "handing in blocks a second pick");
    DcHandInRules::End(two, 2);
    Check(two.quest == 0 && two.list.size() == 1, "the quest handed in leaves the list");
    Check(!DcHandInRules::Waiting(two, 3000, wait), "between picks: no wait");
    Check(DcHandInRules::Next(two, bound, 4000, wait) == 1, "the second after the first");
    Check(two.windowMs == 1000, "the second shares the point's window");
    DcHandInRules::End(two, 1);
    Check(DcHandInRules::Next(two, bound, 5000, wait) == 0 && two.list.empty(), "both handed in: nothing left");

    // One quest with two enders: ending it removes both.
    Plan twin;
    DcHandInRules::Begin(twin, 9, {Ender(3, 12.0f, true, 31), Ender(3, 25.0f, true, 32), Ender(4, 30.0f)});
    Check(DcHandInRules::Next(twin, bound, 0, wait) == 3 && twin.ender == 31, "a quest's nearer ender");
    DcHandInRules::End(twin, 3);
    Check(twin.list.size() == 1 && twin.list[0].quest == 4, "an ended quest leaves with all its enders");

    // The wait is bounded: never past the wait from the point's first pick; then the rest is given up.
    Plan slow;
    DcHandInRules::Begin(slow, 10, {Ender(1, 10.0f), Ender(2, 20.0f)});
    Check(DcHandInRules::Next(slow, bound, 100, wait) == 1, "slow: first pick");
    Check(DcHandInRules::Waiting(slow, 100 + wait - 1, wait), "slow: waited for until the bound");
    Check(!DcHandInRules::Waiting(slow, 100 + wait, wait), "slow: the party never waits past the bound");
    Check(DcHandInRules::Next(slow, bound, 100 + wait, wait) == 0, "slow: the window ran out, nothing next");
    Check(slow.list.empty() && slow.quest == 0, "slow: the rest is given up until the next point");
    Check(DcHandInRules::Next(slow, bound, 100 + 2 * wait, wait) == 0, "slow: stays given up");

    // A window across getMSTime's wrap.
    Plan wrap;
    DcHandInRules::Begin(wrap, 11, {Ender(1, 10.0f)});
    uint32_t const nearWrap = 0xFFFFFF00u;
    Check(DcHandInRules::Next(wrap, bound, nearWrap, wait) == 1, "wrap: picked");
    Check(DcHandInRules::Waiting(wrap, nearWrap + 1000u, wait), "wrap: still waited for after the wrap");

    // A new point starts afresh: a fresh list and window, nothing active.
    DcHandInRules::Begin(slow, 12, {Ender(6, 15.0f)});
    Check(slow.point == 12 && !slow.window && slow.quest == 0, "a new point: fresh");
    Check(DcHandInRules::Next(slow, bound, 500000, wait) == 6, "a new point: its own pick");

    // One tick of the hand-in.
    float const reach = 4.0f;
    Check(DcHandInRules::Decide(true, true, 20.0f, reach) == Act::Walk, "far: walk");
    Check(DcHandInRules::Decide(true, true, 3.0f, reach) == Act::HandIn, "within reach: hand in");
    Check(DcHandInRules::Decide(false, true, 3.0f, reach) == Act::GiveUp, "ender gone or quest not complete: give up");
    Check(DcHandInRules::Decide(true, false, 3.0f, reach) == Act::GiveUp, "window ran out: give up");

    // The row.
    Check(std::string(DcHandInRules::ROW_WORD) == "handin", "the row's word");
    Check(DcHandInRules::Seconds(1000, 13999) == 12, "the row's seconds from the pick");
    Check(DcHandInRules::Seconds(0xFFFFF000u, 0x00001000u) == 8, "the row's seconds across the wrap");

    std::cout << "dc-handin-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
