/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the clock of a standing party (src/Ai/Dungeon/DungeonClear/Util/DcStandRules.h,
// dungeons WJ22, WJ24).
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

    // The way (dungeons WJ24): generated orders of targets, fights, holds, returns and refused routes. No stand
    // (no new lowest rest of the way) lasts past two bounds of free time, after one fresh look.
    bool wayEnds = true;
    bool wayBotsEnd = false;
    bool wayPersonNever = true;
    for (int run = 0; run < 2000; ++run)
    {
        bool const person = run % 4 == 0;
        Way way;
        uint32_t target = 1;
        uint32_t now = 1;
        uint32_t stood = 0;  // free time since the clock started or the last new lowest
        float rest = 400.0f;
        Stall(way, target, now);
        for (int step = 0; step < 3000; ++step)
        {
            now += tick;
            if (random() % 1500 == 0)
            {
                ++target;
                stood = 0;
                rest = 400.0f;
                Stall(way, target, now);
                continue;
            }
            Stall(way, target, now);
            // A refused route gives no rest; one walked to and fro, or after a return, gives any.
            if (random() % 3 != 0)
            {
                rest = 100.0f + static_cast<float>(random() % 300);
                float const before = way.lowest;
                NoteRest(way, target, rest);
                if (way.lowest < before)
                    stood = 0;
            }
            bool const fighting = random() % 10 == 0;
            bool const holding = random() % 10 == 0;
            Verdict const verdict = ObserveWay(way, target, now, fighting, holding, !person);
            if (!fighting && !holding)
                stood += tick;
            if (verdict == Verdict::LookAgain)
            {
                Looked(way.stand);
                stood = 0;
            }
            else if (verdict == Verdict::End)
            {
                wayPersonNever = wayPersonNever && !person;
                wayEnds = wayEnds && way.stand.looked;
                wayBotsEnd = true;
                way = Way{};
                ++target;
                stood = 0;
                Stall(way, target, now);
            }
            if (!person && stood > kWayBoundMs + kStepMs)
                wayEnds = false;
        }
    }
    check(wayEnds, "no way stands longer than a bound before the look and a bound after it");
    check(wayBotsEnd, "some ways end");
    check(wayPersonNever, "a way with a person never ends");

    // The rests of the way of the night's run (yards, one per route search), spread over 368 s.
    {
        float const night[] = {464, 246, 177, 223, 296, 357, 258, 210, 179, 220, 258, 310, 246, 230, 203, 207, 180, 221,
                               262, 296, 312, 213, 208, 252, 263, 210, 256, 177, 220, 250, 345, 255, 221, 268, 281, 177,
                               221, 267, 177, 184, 249, 349, 176, 221, 260, 274, 319, 245, 249, 265, 271, 306};
        uint32_t const count = sizeof(night) / sizeof(night[0]);
        Way way;
        Stall(way, 3, 0);
        int looks = 0;
        bool ended = false;
        for (uint32_t now = 1000; now < 368000 && !ended; now += tick)
        {
            NoteRest(way, 3, night[now * count / 368000]);
            Verdict const verdict = ObserveWay(way, 3, now, false, false, true);
            if (verdict == Verdict::LookAgain)
            {
                Looked(way.stand);
                ++looks;
            }
            ended = verdict == Verdict::End;
        }
        check(ended && looks == 1, "the night's to and fro ends after one fresh look");
    }

    // A way that bends back: the straight distance grows, the rest along the route falls, so the clock never runs out.
    {
        Way way;
        Stall(way, 3, 0);
        bool held = true;
        float rest = 600.0f;
        for (uint32_t now = 1000; now < 600000; now += tick)
        {
            if (now % 20000 == 0)
                rest -= 2 * kWayGainYd;
            NoteRest(way, 3, rest);
            held = held && ObserveWay(way, 3, now, false, false, true) == Verdict::Hold;
        }
        check(held, "a way that bends back does not end");
    }

    // A target the leader reaches after the return: the next target starts without a clock.
    {
        Way way;
        Stall(way, 3, 0);
        uint32_t now = 0;
        while (ObserveWay(way, 3, now += tick, false, false, true) == Verdict::Hold)
        {
        }
        Looked(way.stand);
        check(ObserveWay(way, 4, now += tick, false, false, true) == Verdict::Hold &&
                  way.stand.kind == Stand::None && !way.stand.looked,
              "another target clears the way's clock");
        check(ObserveWay(way, 4, now + 10 * kWayBoundMs, false, false, true) == Verdict::Hold,
              "a leader that never stalled has no clock");
    }

    std::cout << "dc-stand-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
