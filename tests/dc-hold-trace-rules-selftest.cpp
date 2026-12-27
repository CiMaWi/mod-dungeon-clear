/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the leader's hold trace (src/Ai/Dungeon/DungeonClear/Util/DcHoldTraceRules.h, dungeons WF1a): the
// gate's order, and a line on a change only.
// Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcHoldTraceRules.h"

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
}  // namespace

int main()
{
    using namespace DcHoldTraceRules;
    // The gates, each with everything after it set too.
    {
        Reads in;
        Check(GateOf(in) == Gate::Free, "nothing holds");
        in.away = true;
        Check(GateOf(in) == Gate::Away && std::string(GateWord(Gate::Away)) == "member_away", "a member away");
        in.partyReady = false;
        Check(GateOf(in) == Gate::Rest, "rest goes on while a member is away");
        in.loot = true;
        Check(GateOf(in) == Gate::Loot, "loot before rest");
        in.handIn = true;
        Check(GateOf(in) == Gate::HandIn, "hand-in before loot");
        in.rez = true;
        Check(GateOf(in) == Gate::Rez, "rez before hand-in");
        in.maneuver = true;
        Check(GateOf(in) == Gate::Regroup, "the maneuver before the between-pulls gates");
        in.leaderFlagged = true;
        Check(GateOf(in) == Gate::Grace, "a flag inside the grace");
        in.graceOver = true;
        Check(GateOf(in) == Gate::Regroup, "the grace over: the next gate answers");
        in.scoutHold = true;
        Check(GateOf(in) == Gate::Scout, "scout");
        in.combatEngine = true;
        Check(GateOf(in) == Gate::Engine, "the combat engine drives nothing");
        in.partyEngaged = true;
        Check(GateOf(in) == Gate::Fight, "a real fight first");
        in.leaderFlagged = false;
        in.combatEngine = false;
        in.scoutHold = false;
        Check(GateOf(in) == Gate::Regroup, "a member's fight does not hold an unflagged leader's ladder");
    }
    // The digest: a creature that evades on its spot counts by its guid, an ordinary fight does not.
    {
        Check(Mix(kDigestSeed, Held::Fight, 7) == Mix(kDigestSeed, Held::Fight, 8), "a fight's holder is no news");
        Check(Mix(kDigestSeed, Held::Spot, 7) != Mix(kDigestSeed, Held::Spot, 8), "a spot's holder is");
        Check(Mix(kDigestSeed, Held::Spot, 7) != Mix(kDigestSeed, Held::Fight, 7), "spot and fight differ");
        uint64_t const ab = Mix(Mix(kDigestSeed, Held::Spot, 7), Held::Clear, 0);
        uint64_t const ba = Mix(Mix(kDigestSeed, Held::Clear, 0), Held::Spot, 7);
        Check(ab != ba, "which member is held matters");
    }
    // A line on a change only, with how long the gate before held.
    {
        Watch w;
        Check(SampleDue(w, 5000), "the first look");
        Check(!SampleDue(w, 5000 + kSampleMs - 1), "not twice within the sample time");
        Check(SampleDue(w, 5000 + kSampleMs), "again after it");
        Check(Step(w, 5000, Gate::Rest, 1) && w.beforeMs == 0, "the first line");
        Check(!Step(w, 6000, Gate::Rest, 1), "no change, no line");
        Check(Step(w, 7000, Gate::Rest, 2) && w.gateSinceMs == 5000, "a member's hold changes, the gate's time runs on");
        Check(Step(w, 9000, Gate::Grace, 2) && w.before == Gate::Rest && w.beforeMs == 4000 && w.gateSinceMs == 9000,
              "a new gate, the old one's time");
        Check(!Step(w, 10000, Gate::Grace, 2), "still, no line");
    }

    std::cout << "dc-hold-trace-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
