/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the party's rest rule (src/Ai/Dungeon/DungeonClear/Util/DcSmartRestDecision.cpp, dungeons-3 WF2b)
// with its shipped values: who starts a rest and what ends it, that nobody can be waited for without eating or
// drinking, and that a rest is not followed by another after one pull. The OLD rule (gate 85 % health and 65 % mana, a
// bot's own meal from 45 % and 40 %) is walked too, to show its dead gap.
// Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcSmartRestDecision.cpp"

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

using DcSmartRestDecision::Decide;
using DcSmartRestDecision::Inputs;
using DcSmartRestDecision::Member;
using DcSmartRestDecision::Result;
using Party = std::vector<Member>;

constexpr std::uint32_t kMaxRestMs = 180000;  // DC_SMART_REST_MAX_MS

Inputs Idle()
{
    Inputs in;  // the defaults are the registry's
    in.maxRestMs = kMaxRestMs;
    return in;
}

Inputs Resting(std::uint32_t elapsedMs = 1000)
{
    Inputs in = Idle();
    in.latched = true;
    in.restElapsedMs = elapsedMs;
    return in;
}

Member Of(float hp, float mana, bool heals = false) { return {hp, mana, true, heals}; }
Member NoMana(float hp) { return {hp, 100.0f, false, false}; }

// Tank, healer, two mana dealers, one without mana
Party Full() { return {NoMana(100), Of(100, 100, true), Of(100, 100), Of(100, 100), NoMana(100)}; }

// A member the latch waits for eats or drinks: it is under the meal's target in what it lacks
bool Eats(Member const& m)
{
    float const target = static_cast<float>(DcSmartRestDecision::kMealTargetPct);
    bool const lacksHealth = m.hpPct < DcSmartRestDecision::kReleasePct;
    bool const lacksMana = m.isManaUser && m.manaPct < DcSmartRestDecision::kManaReleasePct;
    return (!lacksHealth || m.hpPct < target) && (!lacksMana || m.manaPct < target) && (lacksHealth || lacksMana);
}

bool OldWaitsFor(Member const& m) { return m.hpPct < 85.0f || (m.isManaUser && m.manaPct < 65.0f); }
bool OldEats(Member const& m) { return m.hpPct < 45.0f || (m.isManaUser && m.manaPct < 40.0f); }

struct Walk
{
    int states = 0;
    int rests = 0;
    int dead = 0;    // new rule: a member waited for that does not eat
    int stuck = 0;   // new rule: latched with nobody under a release bar
    int oldGap = 0;  // old rule: the leader waits and nobody eats

    void Visit(Party const& p)
    {
        ++states;
        for (bool const latched : {false, true})
        {
            Result const entry = Decide(latched ? Resting() : Idle(), p);
            if (!entry.latched)
                continue;
            ++rests;
            // The next tick holds by the release bars: they are who is waited for
            Result const hold = Decide(Resting(), p);
            if (!hold.latched || hold.blockers.empty())
                ++stuck;
            for (std::size_t const i : hold.blockers)
                if (!Eats(p[i]))
                    ++dead;
        }
        if (std::any_of(p.begin(), p.end(), OldWaitsFor) && std::none_of(p.begin(), p.end(), OldEats))
            ++oldGap;
    }
};
}  // namespace

int main()
{
    // Who starts a rest
    {
        Party p = Full();
        Check(!Decide(Idle(), p).latched, "a full party goes on");
        p[1].manaPct = 40;
        Check(!Decide(Idle(), p).latched, "a healer at 40 % goes on");
        p[1].manaPct = 39;
        Check(Decide(Idle(), p).latched, "a healer under 40 % rests");
        p = Full();
        p[2].manaPct = 10;
        Check(!Decide(Idle(), p).latched, "a dealer at 10 % goes on");
        p[2].manaPct = 9;
        Check(Decide(Idle(), p).latched, "a dealer under 10 % rests");
        for (std::size_t i = 0; i < 5; ++i)
        {
            p = Full();
            p[i].hpPct = 50;
            bool const at = Decide(Idle(), p).latched;
            p[i].hpPct = 49;
            Check(!at && Decide(Idle(), p).latched, "health under 50 % rests, member " + std::to_string(i));
        }
        bool held = false;
        for (int mana = 11; mana <= 64; ++mana)
        {
            p = Full();
            p[2].manaPct = p[3].manaPct = static_cast<float>(mana);
            held = held || Decide(Idle(), p).latched;
        }
        Check(!held, "dealers at 11 to 64 % mana never hold the party");
    }
    // What ends it
    {
        Party p = Full();
        p[1].manaPct = 89;
        Check(Decide(Resting(), p).latched, "a rest goes on at 89 % mana");
        p[1].manaPct = 90;
        Check(!Decide(Resting(), p).latched, "and ends at 90 %");
        p[0].hpPct = 99;
        Check(Decide(Resting(), p).latched, "a rest goes on at 99 % health");
        p[0].hpPct = 99.6f;
        Check(!Decide(Resting(), p).latched, "and ends when it is full");
    }
    // Before a boss: mana at the release bar, health not
    {
        Inputs boss = Idle();
        boss.bossPull = true;
        Party p = Full();
        p[2].manaPct = 89;
        Check(Decide(boss, p).latched && !Decide(Idle(), p).latched, "before a boss a dealer at 89 % rests");
        p[2].manaPct = 90;
        p[0].hpPct = 60;
        Check(!Decide(boss, p).latched, "before a boss 90 % mana is enough, and health has no bar of its own");
    }
    // The bound and the pause after it
    {
        Party p = Full();
        p[1].manaPct = 20;
        Result r = Decide(Resting(kMaxRestMs - 1), p);
        Check(r.latched && !r.timedOut, "a rest holds until 180 s");
        r = Decide(Resting(kMaxRestMs), p);
        Check(!r.latched && r.timedOut, "and ends there");
        Inputs pause = Idle();
        pause.rearmed = false;
        Check(!Decide(pause, p).latched, "no new rest in the pause after it");
        Check(Decide(Idle(), p).latched, "a new one after the pause");
    }
    // A fight inside a rest costs its clock 30 s at most: 20 s of rest, six minutes of fight, 130 s more
    {
        using DcSmartRestDecision::ClockStart;
        Party p = Full();
        p[1].manaPct = 9;
        std::uint32_t now = 1000;
        std::uint32_t since = now;
        std::uint32_t seen = now;
        std::uint32_t rested = 0;
        for (int tick = 0; tick < 1000; ++tick)
        {
            std::uint32_t const step = tick == 20 ? 360000 : 1000;
            now += step;
            since = ClockStart(since, seen, now);
            seen = now;
            if (!Decide(Resting(now - since), p).latched)
                break;
            rested += step == 1000 ? step : 0;
        }
        Check(rested == kMaxRestMs - DcSmartRestDecision::kClockGapMs - 1000,
              "a fight inside a rest uses up 30 s of its 180");
        Check(ClockStart(1000, 9000, 39000) == 1000 && ClockStart(1000, 9000, 39001) == 1001,
              "ticks up to 30 s apart count as rest");
        // The leader sleeps through its own meals (10 to 27 s each): one that never gets full still ends the rest
        for (std::uint32_t const meal : {10000u, 27000u, 45000u})
        {
            now = since = seen = 1000;
            int meals = 0;
            for (; meals < 1000; ++meals)
            {
                now += meal;
                since = ClockStart(since, seen, now);
                seen = now;
                if (!Decide(Resting(now - since), p).latched)
                    break;
            }
            Check(meals < 18, "a leader at meals of " + std::to_string(meal) + " ms still reaches the bound");
        }
    }
    // Nobody can eat
    {
        Party p = Full();
        for (Member& m : p)
            m.hpPct = m.manaPct = 5;
        Inputs in = Idle();
        in.canRest = false;
        in.bossPull = true;
        Check(!Decide(in, p).latched, "no rest begins while nobody can eat");
        in = Resting(kMaxRestMs);
        in.canRest = false;
        Result const r = Decide(in, p);
        Check(!r.latched && !r.timedOut && r.blockers.empty(), "a running one ends at once, and not as a timeout");
    }
    // No dead gap: healer and dealer over every step of 5 %, with the tank at three healths; then all five members
    // over a coarse grid around the lines of both rules
    {
        Walk w;
        for (float const tank : {40.0f, 70.0f, 100.0f})
            for (int hh = 5; hh <= 100; hh += 5)
                for (int hm = 0; hm <= 100; hm += 5)
                    for (int dh = 5; dh <= 100; dh += 5)
                        for (int dm = 0; dm <= 100; dm += 5)
                        {
                            Party p = Full();
                            p[0].hpPct = tank;
                            p[1] = Of(static_cast<float>(hh), static_cast<float>(hm), true);
                            p[2] = Of(static_cast<float>(dh), static_cast<float>(dm));
                            w.Visit(p);
                        }
        std::vector<std::pair<float, float>> const grid = {{100, 100}, {100, 60}, {100, 35}, {100, 5},
                                                           {99, 89},   {60, 100}, {60, 45},  {40, 95}};
        for (auto const& a : grid)
            for (auto const& b : grid)
                for (auto const& c : grid)
                    for (auto const& d : grid)
                        for (auto const& e : grid)
                            w.Visit({NoMana(a.first), Of(b.first, b.second, true), Of(c.first, c.second),
                                     Of(d.first, d.second), NoMana(e.first)});
        std::cout << "states " << w.states << ", rests " << w.rests << "; waited for and not eating: new rule "
                  << w.dead << ", old rule " << w.oldGap << " states where nobody eats\n";
        Check(w.rests > 0 && w.dead == 0, "whoever a rest waits for eats or drinks");
        Check(w.stuck == 0, "no rest holds with nobody to wait for");
        Check(w.oldGap > 0, "the old rule has states where the leader waits and nobody eats");
    }
    // A run of 40 pulls: each costs the healer 12 % and the dealers 9 % mana; a rest gives 5 % a second
    {
        Party p = Full();
        int rests = 0;
        int sinceRest = 100;
        int shortest = 100;
        int longestS = 0;
        for (int pull = 0; pull < 40; ++pull)
        {
            if (Decide(Idle(), p).latched)
            {
                ++rests;
                shortest = std::min(shortest, sinceRest);
                sinceRest = 0;
                int s = 0;
                while (Decide(Resting(static_cast<std::uint32_t>(s) * 1000), p).latched)
                {
                    ++s;
                    for (Member& m : p)
                    {
                        m.hpPct = std::min(100.0f, m.hpPct + 5);
                        m.manaPct = std::min(100.0f, m.manaPct + 5);
                    }
                }
                longestS = std::max(longestS, s);
            }
            p[1].manaPct = std::max(0.0f, p[1].manaPct - 12);
            p[2].manaPct = std::max(0.0f, p[2].manaPct - 9);
            p[3].manaPct = std::max(0.0f, p[3].manaPct - 9);
            ++sinceRest;
        }
        std::cout << "40 pulls: " << rests << " rests, at least " << shortest << " pulls apart, at most " << longestS
                  << " s\n";
        Check(rests > 0 && shortest >= 4 && longestS < 20, "a rest lasts for several pulls");
    }

    std::cout << "dc-smart-rest: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
