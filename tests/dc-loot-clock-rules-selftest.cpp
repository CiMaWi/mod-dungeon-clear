/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the loot clock (src/Ai/Dungeon/DungeonClear/Util/DcLootClockRules.h, dungeons-2 WE12): armed at
// the first waiting tick, cleared when the wait ends, re-armed after a gap (a fight between two waits), timed out once
// per arm. Includes the OLD rule (a start that only a non-waiting tick resets) to show the fight case reads 70 s there.
// Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcLootClockRules.h"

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

using namespace DcLootClockRules;
constexpr uint32_t kTimeout = 15000;

// The clock before WE12 (DcAdvanceAction.cpp): the start is kept across ticks that do not run the call.
uint32_t OldAge(uint32_t& start, uint32_t now, bool yielding)
{
    if (!yielding)
    {
        start = 0;
        return 0;
    }
    if (start == 0)
        start = now;
    return now - start;
}
}  // namespace

int main()
{
    // Arm at the first waiting tick, age grows 1 s per tick, timeout at exactly 15 s, once.
    {
        Clock c;
        uint32_t t = 1000;
        Check(Step(c, t, true, kTimeout) == Result::Waiting && Age(c, t) == 0, "arms at the first waiting tick");
        bool ok = true;
        for (int i = 1; i < 15; ++i)
        {
            t += 1000;
            ok = ok && Step(c, t, true, kTimeout) == Result::Waiting && Age(c, t) == uint32_t(i) * 1000;
        }
        Check(ok, "waiting for 14 s");
        t += 1000;
        Check(Step(c, t, true, kTimeout) == Result::TimedOut && Age(c, t) == 15000, "times out at exactly 15 s");
        t += 1000;
        Check(Step(c, t, true, kTimeout) == Result::Expired, "the next tick is Expired, no second report");
        t += 1000;
        Check(Step(c, t, true, kTimeout) == Result::Expired, "and the one after");
    }
    // A non-waiting tick clears; the next wait re-arms.
    {
        Clock c;
        Step(c, 1000, true, kTimeout);
        Step(c, 2000, true, kTimeout);
        Check(Step(c, 3000, false, kTimeout) == Result::Idle && !c.armed, "a non-waiting tick clears");
        Check(Step(c, 4000, true, kTimeout) == Result::Waiting && Age(c, 4000) == 0, "the next wait re-arms");
    }
    // A fight between two waits: 70 s without a call. The old rule reads 70 s; the new reads 0.
    {
        Clock c;
        uint32_t start = 0;
        uint32_t t = 1000;
        for (int i = 0; i < 6; ++i, t += 1000)
        {
            Step(c, t, true, kTimeout);
            OldAge(start, t, true);
        }
        t += 70000;  // the fight: no call
        Check(OldAge(start, t, true) >= 70000, "old rule: the first tick after the fight reads 70 s or more");
        Check(Step(c, t, true, kTimeout) == Result::Waiting && Age(c, t) == 0,
              "new rule: the first tick after the fight is a new arm (Waiting, age 0)");
        t += 1000;
        Check(Step(c, t, true, kTimeout) == Result::Waiting && Age(c, t) == 1000, "and it counts from there");
    }
    // A fight after an arm that already timed out: the next wait is a fresh arm that can report again, once.
    {
        Clock c;
        uint32_t t = 0;
        int reports = 0;
        for (; t <= 16000; t += 1000)
            reports += Step(c, t, true, kTimeout) == Result::TimedOut;
        t += 40000;
        for (uint32_t end = t + 17000; t <= end; t += 1000)
            reports += Step(c, t, true, kTimeout) == Result::TimedOut;
        Check(reports == 2, "two holds, each reports once");
    }
    // A fight shorter than the stale bound: the gap alone keeps the old arm, the combat start clears it.
    {
        Clock gapOnly;
        Clock c;
        uint32_t t = 1000;
        for (int i = 0; i < 10; ++i, t += 1000)
        {
            Step(gapOnly, t, true, kTimeout);
            Step(c, t, true, kTimeout);
        }
        Fought(c);
        t += 7000;
        Check(Step(gapOnly, t, true, kTimeout) == Result::TimedOut, "a 7 s fight seen only as a gap times out at once");
        Check(Step(c, t, true, kTimeout) == Result::Waiting && Age(c, t) == 0, "the combat start makes it a new wait");
    }
    // Slow ticks (WPE40b: a leader without a fight ticks up to 5 s apart) still reach the timeout.
    {
        Clock c;
        Result last = Result::Idle;
        uint32_t t = 1000;
        for (; last != Result::TimedOut && t < 1000 + 3 * kTimeout; t += 5000)
            last = Step(c, t, true, kTimeout);
        Check(last == Result::TimedOut, "ticks 5 s apart: the wait still times out");
    }

    // A gap inside the stale bound does not restart the wait.
    {
        Clock c;
        Step(c, 1000, true, kTimeout);
        Step(c, 1000 + kStaleMs, true, kTimeout);
        Check(Age(c, 1000 + kStaleMs) == kStaleMs, "a gap of the stale bound keeps the arm");
        Step(c, 1000 + kStaleMs + kStaleMs + 1, true, kTimeout);
        Check(Age(c, 1000 + 2 * kStaleMs + 1) == 0, "a gap above the stale bound re-arms");
    }
    // Model loop: random waits, fights (gaps), non-waiting ticks. A reported age never exceeds timeout + stale bound.
    {
        uint32_t seed = 12345;
        auto rnd = [&seed](uint32_t n)
        {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 8) % n;
        };
        Clock c;
        uint32_t t = 100;
        uint32_t maxAge = 0;
        int reports = 0;
        for (int i = 0; i < 20000; ++i)
        {
            uint32_t kind = rnd(100);
            if (kind < 3)
                t += 20000 + rnd(80000);  // a fight: no call
            else
                t += 100 + rnd(1900);
            bool yielding = kind >= 8;
            Result r = Step(c, t, yielding, kTimeout);
            if (r == Result::TimedOut)
            {
                ++reports;
                if (Age(c, t) > maxAge)
                    maxAge = Age(c, t);
            }
        }
        Check(reports > 0, "the model loop reached timeouts");
        Check(maxAge <= kTimeout + kStaleMs, "model loop: a reported age is at most timeout + one tick");
        std::cout << "max reported age " << maxAge << " ms over " << reports << " reports\n";
    }

    std::cout << "dc-loot-clock-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
