/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the clock of a standing party (src/Ai/Dungeon/DungeonClear/Util/DcStandRules.h, dungeons WJ22).
// Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <iostream>
#include <random>

#include "Ai/Dungeon/DungeonClear/Util/DcStandRules.h"

int main()
{
    using namespace DcStandRules;
    int passed = 0;
    int failed = 0;
    auto check = [&](bool ok, char const* what)
    {
        if (ok)
            ++passed;
        else
        {
            ++failed;
            std::cout << "FAIL: " << what << "\n";
        }
    };

    constexpr uint32_t bound = kDoorBoundMs;
    constexpr uint32_t tick = 1000;

    // Generated orders of holds, fights, gaps and moves: every stand ends in gone on or end within two bounds of
    // held time, whatever the fights and gaps in between; with a person it never ends.
    std::mt19937 random(22);
    bool endsInTime = true;
    bool botsEnd = false;
    bool botsGoOn = false;
    bool personNeverEnds = true;
    for (int run = 0; run < 2000; ++run)
    {
        bool const person = run % 4 == 0;
        uint32_t const moveOdds = run % 2 ? 40 : 1000;
        State state;
        uint32_t now = 1;
        uint32_t held = 0;  // the stand's time without a fight or a gap
        int looks = 0;
        for (int step = 0; step < 2000; ++step)
        {
            uint32_t const draw = random() % 100;
            if (random() % moveOdds == 0)
            {
                state = State{};  // gone on
                botsGoOn = botsGoOn || !person;
                held = 0;
                looks = 0;
                continue;
            }
            bool const fighting = draw < 20;
            bool const gap = draw >= 95;
            now += gap ? 90000 : tick;
            bool const first = state.kind == Stand::None;
            Verdict const verdict = Observe(state, {Stand::Door, 7, 3, now, fighting, !person}, bound);
            if (!fighting && !first)
                held += gap ? kStepMs : tick;
            if (verdict == Verdict::LookAgain)
            {
                Looked(state);
                ++looks;
            }
            else if (verdict == Verdict::End)
            {
                personNeverEnds = personNeverEnds && !person;
                endsInTime = endsInTime && looks == 1 && held <= 2 * (bound + kStepMs);
                botsEnd = true;
                state = State{};
                held = 0;
                looks = 0;
            }
            if (!person && (looks > 1 || held > 2 * (bound + kStepMs)))
                endsInTime = false;
        }
    }
    check(endsInTime, "every stand ends within two bounds plus the fights, after one fresh look");
    check(botsEnd, "some stands end");
    check(botsGoOn, "some stands go on");
    check(personNeverEnds, "a party with a person never ends");

    State state;
    Sight sight{Stand::Door, 7, 3, 1000, false, true};
    auto holdFor = [&](uint32_t ms)
    {
        Verdict verdict = Verdict::Hold;
        for (uint32_t t = 0; t < ms; t += tick)
        {
            sight.nowMs += tick;
            verdict = Observe(state, sight, bound);
        }
        return verdict;
    };
    Observe(state, sight, bound);
    check(holdFor(bound - tick) == Verdict::Hold, "holds below the bound");
    check(holdFor(tick) == Verdict::LookAgain, "looks again at the bound");
    Looked(state);
    check(holdFor(bound - tick) == Verdict::Hold, "holds again after the fresh look");
    check(holdFor(tick) == Verdict::End, "then ends");
    sight.subject = 8;
    check(holdFor(tick) == Verdict::Hold && !state.looked, "another door is another stand");
    holdFor(bound);
    sight.boss = 4;
    check(holdFor(tick) == Verdict::Hold, "another next boss is another stand");

    std::cout << "dc-stand-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
