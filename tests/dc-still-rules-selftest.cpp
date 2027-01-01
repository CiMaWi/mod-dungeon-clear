/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the run's no-progress clock (src/Ai/Dungeon/DungeonClear/Util/DcStillRules.h, dungeons DN20a).
// Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <functional>
#include <iostream>

#include "Ai/Dungeon/DungeonClear/Util/DcStillRules.h"

namespace
{
using namespace DcStillRules;

constexpr uint32_t kMinute = 60000;

// A party of five that stands at x = 0 before boss 1, 100 yd away
Facts Standing()
{
    Facts facts;
    facts.bossEntry = 1;
    facts.bossDist = 100.f;
    facts.leader = 1;
    for (uint64_t guid = 1; guid <= 5; ++guid)
        facts.members.push_back({guid, {static_cast<float>(guid), 0.f, 0.f}});
    return facts;
}

void MoveTo(Facts& facts, float x)
{
    for (Member& member : facts.members)
        member.pos.x = x + static_cast<float>(member.guid);
}

struct Outcome
{
    uint32_t endMs = 0;  // of the first End or Done, 0: none
    Verdict end = Verdict::Go;
    int tells = 0;
    uint32_t firstTellMs = 0;
    uint32_t lastTellMs = 0;
};

// One tick a second, from second 1 on; `script` changes the facts and feeds the state before each look
Outcome Run(State& state, uint32_t minutes, std::function<void(State&, Facts&, uint32_t)> const& script = nullptr,
            bool person = false, bool nothingLeft = false, uint32_t startMs = 1000)
{
    Outcome out;
    Facts facts = Standing();
    for (uint32_t ms = 0; ms <= minutes * kMinute; ms += 1000)
    {
        uint32_t const now = startMs + ms;
        if (script)
            script(state, facts, ms);
        if (Due(state, now))
            Look(state, facts, now);
        Verdict const verdict = Ask(state, {now, person, nothingLeft});
        if (verdict == Verdict::Tell)
        {
            if (!out.tells++)
                out.firstTellMs = ms;
            out.lastTellMs = ms;
        }
        else if (verdict != Verdict::Go && !out.endMs)
        {
            out.endMs = ms;
            out.end = verdict;
            break;
        }
    }
    return out;
}
}  // namespace

int main()
{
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
    auto endsAt = [](Outcome const& out, uint32_t minute)
    { return out.end == Verdict::End && out.endMs == minute * kMinute; };

    {
        // A fight without end: the party moves about in its cell and kills the same adds, summoned one by one
        State state;
        Outcome const out = Run(state, 120,
                                [](State& s, Facts& f, uint32_t ms)
                                {
                                    MoveTo(f, (ms / 1000) % 2 ? 3.f : 0.f);
                                    if (ms && ms % 10000 == 0)
                                        Killed(s, 0, 77, 1000 + ms);
                                });
        // the adds count up to their cap (40 in 400 s), then nothing does
        check(out.end == Verdict::End && out.endMs == 400000 + kBoundMs, "a fight without end is ended");
    }
    {
        State state;
        Outcome const out = Run(state, 60, [](State&, Facts& f, uint32_t ms) { MoveTo(f, (ms / 1000) % 9 * 1.f); });
        check(endsAt(out, 20), "a fight without a kill ends at the bound");
    }
    {
        // A door looked at anew every 60 s: the party walks up and back over ground it knows
        State state;
        Outcome const out = Run(state, 60,
                                [](State& s, Facts& f, uint32_t ms)
                                {
                                    MoveTo(f, (ms / 1000) % 60 < 5 ? 10.f : 0.f);
                                    f.bossDist = (ms / 1000) % 60 < 5 ? 100.f : 100.5f;
                                    Stage(s, 3, 0);
                                });
        check(endsAt(out, 20), "a door looked at anew ends at the bound");
    }
    {
        // A new leader at minute 15, with fewer anchors of its own; the run's record goes along
        State state;
        State moved;
        Outcome const before = Run(state, 14, [](State&, Facts& f, uint32_t) { f.anchors = 2; });
        moved = state;
        Outcome const after = Run(
            moved, 30,
            [](State&, Facts& f, uint32_t)
            {
                f.leader = 2;
                f.anchors = 1;
            },
            false, false, 1000 + 15 * kMinute);
        check(!before.endMs && endsAt(after, 5), "a new leader does not start the clock anew");
    }
    {
        State state;
        check(endsAt(Run(state, 60), 20), "a pause ends at the bound");
    }
    {
        // A hidden creature's wait: the event's step runs and never ends
        State state;
        Outcome const out = Run(state, 60, [](State& s, Facts&, uint32_t) { Stage(s, 4, 2); });
        check(endsAt(out, 20), "a hidden creature's wait ends at the bound");
    }
    {
        // A repeatable event that reaches the same step again and again
        State state;
        Outcome const out = Run(state, 60,
                                [](State& s, Facts&, uint32_t ms)
                                {
                                    Stage(s, 5, 0);
                                    if (ms && ms % (2 * kMinute) == 0)
                                        Reached(s, 5, 1, 1000 + ms);
                                });
        check(endsAt(out, 22), "a repeated step is no progress");
    }
    {
        State state;
        Outcome const out = Run(state, 60,
                                [](State& s, Facts&, uint32_t ms)
                                {
                                    if (ms == kMinute || ms == 10 * kMinute || ms == 19 * kMinute)
                                        Killed(s, 500, 77, 1000 + ms);
                                });
        check(endsAt(out, 21), "the same creature killed again after its respawn is no progress");
    }
    {
        // Forward for 5 min, wiped, released (a jump back), 10 min of the way back, then on
        State state;
        Outcome const out =
            Run(state, 40,
                [](State&, Facts& f, uint32_t ms)
                {
                    if (ms <= 5 * kMinute)
                        MoveTo(f, static_cast<float>(ms / 1000));
                    else if (ms <= 15 * kMinute)
                        MoveTo(f, 300.f * static_cast<float>(ms - 5 * kMinute) / static_cast<float>(10 * kMinute));
                    else
                        MoveTo(f, 300.f + static_cast<float>(ms / 1000 - 900));
                });
        check(!out.endMs, "a way back of 10 min after a wipe goes on");
    }
    {
        // A stop: the restored run has a new record and is stamped at its first look, however late
        State state;
        Outcome const out = Run(state, 60, nullptr, false, false, 3 * 60 * kMinute);
        check(endsAt(out, 20), "a restored run starts at 0");
    }
    {
        State state;
        Outcome const out = Run(state, 59, nullptr, true);
        check(!out.endMs && out.tells == 2 && out.firstTellMs == 20 * kMinute && out.lastTellMs == 40 * kMinute,
              "a person is told once per bound");
    }
    {
        // What the tick asks agrees with the answer, at a bound of its own
        State state;
        check(!Over(state, 90000, kTestBoundMs), "an unarmed clock is not over");
        Sign(state, 1000);
        check(!Over(state, 1000 + kTestBoundMs - 1, kTestBoundMs), "short bound: not yet");
        check(Over(state, 1000 + kTestBoundMs, kTestBoundMs) && !Over(state, 1000 + kTestBoundMs, kBoundMs),
              "over at its own bound only");
        check(Ask(state, {1000 + kTestBoundMs, true, false, kTestBoundMs}) == Verdict::Tell &&
                  !Over(state, 1000 + 2 * kTestBoundMs - 1, kTestBoundMs) &&
                  Over(state, 1000 + 2 * kTestBoundMs, kTestBoundMs),
              "a person told is asked about again after the next bound");
        check(Ask(state, {1000 + 2 * kTestBoundMs, false, false, kTestBoundMs}) == Verdict::End, "short bound: ended");
    }
    {
        State state;
        Outcome const out = Run(state, 30, nullptr, false, true);
        check(out.end == Verdict::Done && out.endMs == 20 * kMinute, "nothing left to do ends done");
    }
    {
        // Two targets that take turns: neither distance ever gets lower
        State state;
        Outcome const out = Run(state, 60,
                                [](State&, Facts& f, uint32_t ms)
                                {
                                    f.bossEntry = (ms / 5000) % 2 ? 2 : 1;
                                    f.bossDist = (ms / 5000) % 2 ? 40.f : 100.f;
                                });
        check(endsAt(out, 20), "alternating targets are no progress");
    }
    {
        // Teleported to a new place every 2 min
        State state;
        Outcome const out = Run(state, 60,
                                [](State&, Facts& f, uint32_t ms)
                                {
                                    MoveTo(f, 500.f * static_cast<float>(ms / (2 * kMinute)));
                                    f.bossDist = 100.f - static_cast<float>(ms / (2 * kMinute));
                                });
        check(endsAt(out, 20), "a teleport is no progress");
    }
    {
        // A member that first shows up at a new place
        State state;
        Outcome const out = Run(state, 60,
                                [](State&, Facts& f, uint32_t ms)
                                {
                                    if (ms == 10 * kMinute)
                                        f.members.push_back({6, {900.f, 0.f, 0.f}});
                                });
        check(endsAt(out, 20), "a member seen the first time is no progress");
    }

    // Each sign, once at minute 10, moves the end to minute 30
    auto sign = [&](char const* what, std::function<void(State&, Facts&, uint32_t)> const& at)
    {
        State state;
        Outcome const out = Run(state, 60,
                                [&](State& s, Facts& f, uint32_t ms)
                                {
                                    if (ms >= 10 * kMinute)
                                        at(s, f, ms);
                                });
        check(endsAt(out, 30), what);
    };
    sign("an encounter is progress", [](State&, Facts& f, uint32_t) { f.mask = 1; });
    sign("an anchor is progress", [](State&, Facts& f, uint32_t) { f.anchors = 1; });
    sign("nearer than ever is progress", [](State&, Facts& f, uint32_t) { f.bossDist = 90.f; });
    sign("a new cell is progress", [](State&, Facts& f, uint32_t) { MoveTo(f, 20.f); });
    sign("a new kill is progress", [](State& s, Facts&, uint32_t ms) { Killed(s, 9, 77, 1000 + ms); });
    sign("a new step is progress", [](State& s, Facts&, uint32_t ms) { Reached(s, 6, 1, 1000 + ms); });

    std::cout << "dc-still-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
