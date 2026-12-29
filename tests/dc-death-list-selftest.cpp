/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the deaths a test run takes (src/TestRun/DcDeathList.h, test-tools-12 TD5): every death counts,
// however soon the next one or the raise follows. Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>`
// (tests/selftests.json).
#include <iostream>
#include <string>
#include <vector>

#include "TestRun/DcDeathList.h"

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

DcDeathWatch::Death Fell(std::uint64_t member, std::uint32_t atMs, std::uint32_t mapId = 33)
{
    DcDeathWatch::Death death;
    death.member = member;
    death.name = "m" + std::to_string(member);
    death.mapId = mapId;
    death.atMs = atMs;
    return death;
}

std::string Text(std::vector<DcDeathWatch::Death> const& deaths)
{
    std::string text;
    for (DcDeathWatch::Death const& death : deaths)
        text += death.name + "@" + std::to_string(death.atMs) + " ";
    return text;
}
}

int main()
{
    using namespace DcDeathWatch;

    std::vector<std::uint64_t> const party = {1, 2, 3};
    DeathList list;
    Check(list.Take(party, 33).empty(), "nobody died");

    list.Add(Fell(1, 100));
    Check(Text(list.Take(party, 33)) == "m1@100 ", "a death before the first look");
    Check(list.Take(party, 33).empty(), "a death is taken once");

    list.Add(Fell(1, 200));
    list.Add(Fell(2, 300));
    list.Add(Fell(1, 400));
    Check(Text(list.Take(party, 33)) == "m1@200 m2@300 m1@400 ", "one member twice between two looks, in order");

    list.Add(Fell(3, 500));
    list.Add(Fell(1, 500));
    list.Add(Fell(2, 500));
    Check(Text(list.Take(party, 33)) == "m3@500 m1@500 m2@500 ", "three members in one instant");

    list.Add(Fell(1, 600, 0));
    list.Add(Fell(2, 610));
    Check(Text(list.Take(party, 33)) == "m2@610 ", "a death on another map does not count");
    Check(list.Take(party, 0).empty(), "and is not kept");

    list.Add(Fell(9, 700));
    list.Add(Fell(1, 710));
    Check(Text(list.Take(party, 33)) == "m1@710 ", "another run's death is not this run's");
    Check(Text(list.Take({9}, 33)) == "m9@700 ", "and waits for its own run");

    list.Add(Fell(1, 800));
    list.Add(Fell(2, 810));
    list.Drop(1);
    Check(Text(list.Take(party, 33)) == "m2@810 ", "a member no longer watched leaves no death");

    Check(SecondOfRun(61500, 700) == 60, "the second the death fell in, not the look's");
    Check(SecondOfRun(300, 900) == 0, "never before the run's start");

    std::cout << "dc-death-list: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
