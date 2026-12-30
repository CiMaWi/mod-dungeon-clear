/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of who leads (src/Ai/Dungeon/DungeonClear/Util/DcLeaderElection.h): which tank bot drives the run,
// as t/TestLeaderElection.cpp has it, and behind whom a bot walks when a person goes first (groups-3 GC15). Run by the
// hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcLeaderElection.h"

using namespace DcLeaderElection;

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

void CaseElect()
{
    Candidate const plain;
    Candidate const mainTank{false, true};
    Candidate const runOwner{true, false};
    Candidate const both{true, true};
    Check(Elect({}) == -1, "somebody leads a party without a tank bot");
    Check(Elect({plain}) == 0, "the only tank bot does not lead");
    Check(Elect({plain, plain, plain}) == 0, "without a main tank the first in the group's order leads");
    Check(Elect({plain, plain, mainTank}) == 2, "the main tank does not lead");
    Check(Elect({mainTank, plain, runOwner}) == 2, "a main tank flagged later takes the run's lead");
    Check(Elect({plain, both}) == 1, "the run's owner that is the main tank does not lead");
}

// Every combination of the facts against the rule in words
void CaseWay()
{
    int tanks = 0;
    int persons = 0;
    for (int bits = 0; bits < 256; ++bits)
    {
        WayFacts facts;
        facts.stays = (bits & 1) != 0;
        facts.tankGoes = (bits & 2) != 0;
        facts.withPerson = (bits & 4) != 0;
        facts.personFirst = (bits & 8) != 0;
        facts.held = (bits & 16) != 0;
        facts.ends = (bits & 32) != 0;
        facts.personHere = (bits & 64) != 0;
        facts.helps = (bits & 128) != 0;
        Way const way = WayOf(facts);
        std::string const at = " (facts " + std::to_string(bits) + ")";
        tanks += way == Way::Tank;
        persons += way == Way::Person;
        Check(!facts.stays || way == Way::Nobody, "a bot told to stay walks off" + at);
        Check(facts.stays || !facts.tankGoes || facts.helps || way == Way::Tank,
              "a run that goes is left for the person" + at);
        Check(facts.tankGoes || way != Way::Tank, "a tank without a running run is followed" + at);
        Check(way != Way::Person || facts.helps || (facts.withPerson && facts.personFirst && facts.personHere),
              "a person is followed that does not go first, or is dead or away" + at);
        Check(way != Way::Person || facts.helps || (!facts.held && !facts.ends),
              "the party follows though it waits or leaves" + at);
    }
    Check(tanks == 56 && persons == 17, "the tank's run or the person goes first in other cases than named");
}

// "I'll lead" in the middle of a run, then "you lead": behind the tank until its run rests, never behind both
void CaseSwitch()
{
    WayFacts facts;
    facts.withPerson = facts.personHere = facts.tankGoes = true;
    Check(WayOf(facts) == Way::Tank, "the tank bot goes first and is not followed");
    facts.personFirst = true;
    Check(WayOf(facts) == Way::Tank, "the party leaves its tank before the run rests");
    facts.tankGoes = false;
    Check(WayOf(facts) == Way::Person, "the party does not come along with the person");
    facts.personFirst = false;
    Check(WayOf(facts) == Way::Nobody, "the party still follows a person that gave the lead back");
    facts.tankGoes = true;
    Check(WayOf(facts) == Way::Tank, "the party does not follow the run that goes on");
    facts.helps = true;
    Check(WayOf(facts) == Way::Person, "the party does not come to the person's fight, the tank's run going");

    // Groups-4 GD.1: one told to wait goes with nobody, not even to the person's fight, until it is freed
    facts.stays = true;
    Check(WayOf(facts) == Way::Nobody, "a waiting bot walks to the person's fight");
    facts.helps = false;
    Check(WayOf(facts) == Way::Nobody, "a waiting bot goes on with the tank");
    facts.stays = false;
    Check(WayOf(facts) == Way::Tank, "a freed bot does not come along");
}
}  // namespace

int main()
{
    CaseElect();
    CaseWay();
    CaseSwitch();
    std::cout << "dc-leader-election: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
