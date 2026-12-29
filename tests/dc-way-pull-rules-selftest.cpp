/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the way-pull rule (src/Ai/Dungeon/DungeonClear/Util/DcWayPullRules.h, pathing-instances PI1): what
// the driver does with a creature that blocked its way (trash, the next boss, another boss, a companion, one gone
// meanwhile), and that each creature holds the driver once at most. Run by the hub's `node tools/selftests.js --repo
// <mod-dungeon-clear>` (tests/selftests.json).
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcWayPullRules.h"

namespace
{
using namespace DcWayPullRules;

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

constexpr uint32_t NEXT = 100;
constexpr uint32_t OTHER = 200;

Run Facts(bool choiceTaken = false)
{
    Run run;
    run.nextEntry = NEXT;
    run.choiceTaken = choiceTaken;
    return run;
}

Blocker Trash(float toNextBossYd = 60.0f)
{
    Blocker b;
    b.alive = true;
    b.attackable = true;
    b.toNextBossYd = toNextBossYd;
    b.besideNext = toNextBossYd >= 0.0f && toNextBossYd <= 10.0f;
    return b;
}

Blocker Boss(uint32_t entry, float toNextBossYd, bool open = true)
{
    Blocker b = Trash(toNextBossYd);
    b.bossEntry = entry;
    b.bossOpen = open;
    return b;
}

void CaseDecide()
{
    Check(Decide(Trash(), Facts()) == Act::Pull, "trash in the way is not the next pull");
    Check(Decide(Trash(-1.0f), Facts()) == Act::Pull, "trash is not the next pull while the next boss is not loaded");
    Check(Decide(Boss(NEXT, 0.0f), Facts()) == Act::FightWithNext, "the next boss is not left to his own path");
    Check(Decide(Boss(NEXT, 0.0f), Facts(true)) == Act::FightWithNext, "a chosen next boss is not left to his path");
    Check(Decide(Boss(OTHER, 60.0f), Facts()) == Act::NextBoss, "another boss in the way does not become the next one");
    Check(Decide(Boss(OTHER, 5.0f), Facts()) == Act::FightWithNext, "a boss beside the next one is not fought with him");
    Check(Decide(Boss(OTHER, 60.0f), Facts(true)) == Act::WalkOn, "another boss displaces a choice made before him");
    Check(Decide(Boss(OTHER, 60.0f, false), Facts()) == Act::WalkOn, "a boss passed over becomes the next one");

    // A companion: no boss of the list, beside the next one (the kept run's case)
    Check(Decide(Trash(0.2f), Facts()) == Act::FightWithNext, "a companion is pulled away from the next boss");
    Check(Decide(Trash(21.0f), Facts()) == Act::Pull, "trash that does not fight beside the next boss is not pulled");
    Blocker formation = Trash(21.0f);
    formation.besideNext = true;
    Check(Decide(formation, Facts()) == Act::FightWithNext, "one of the next boss's formation is pulled before him");
    // A next boss who is pulled back to a camp: he and what stands with him are not named, trash on the way is a pull
    Run pulledBack = Facts();
    pulledBack.nextPulledBack = true;
    Check(Decide(Boss(NEXT, 0.0f), pulledBack) == Act::LeaveToPullBack, "a pulled-back boss is walked to");
    Check(Decide(Trash(5.0f), pulledBack) == Act::LeaveToPullBack, "a pulled-back boss's companion is walked to");
    Check(Decide(Trash(), pulledBack) == Act::Pull, "trash on the way to a pull-back camp is no pull");
    // A summon: its boss owns it
    Blocker summon = Boss(NEXT, 30.0f);
    summon.bossSummon = true;
    Check(Decide(summon, Facts()) == Act::FightWithNext, "the next boss's summon is not fought with him");
    summon.bossEntry = OTHER;
    Check(Decide(summon, Facts()) == Act::NextBoss, "another boss's summon does not bring its boss");
    summon.bossEntry = 0;
    Check(Decide(summon, Facts()) == Act::WalkOn, "the summon of a boss off the list is pulled as trash");

    Blocker gone = Trash();
    gone.alive = false;
    Check(Decide(gone, Facts()) == Act::None, "a creature gone meanwhile is still fought");
    gone.bossEntry = OTHER;
    gone.bossOpen = true;
    Check(Decide(gone, Facts()) == Act::None, "a boss gone meanwhile becomes the next one");
    Blocker immune = Trash();
    immune.attackable = false;
    Check(Decide(immune, Facts()) == Act::WalkOn, "a creature nobody can pull is a pull");
}

// The driver before a pack of `pack` creatures, none of which leaves the way: a tick holds before every creature not
// yet kept (the movement layer names one or several per hold) and the driver keeps them. Returns the holds of 200 ticks
int Holds(std::size_t pack, std::size_t perHold)
{
    std::vector<Held> held;
    int holds = 0;
    for (int tick = 0; tick < 200; ++tick)
    {
        std::vector<uint64_t> by;
        for (uint64_t id = 1; id <= pack && by.size() < perHold; ++id)
            if (std::none_of(held.begin(), held.end(), [id](Held const& h) { return h.guid == id; }))
                by.push_back(id);
        if (by.empty())
            continue;
        ++holds;
        for (uint64_t id : by)
            Keep(held, id, true);
    }
    return holds;
}

void CaseKeep()
{
    Check(Holds(1, 1) == 1, "one creature holds the driver more than once");
    Check(Holds(5, 1) == 5, "a pack named one by one holds more than once each");
    Check(Holds(5, 5) == 1, "a pack named at once holds more than once");
    Check(Holds(kHeldMax, 1) == static_cast<int>(kHeldMax), "a full list repeats a hold");

    std::vector<Held> held;
    for (uint64_t id = 1; id <= kHeldMax + 1; ++id)
        Keep(held, id, true);
    Check(held.size() == kHeldMax && held.front().guid == 2 && held.back().guid == kHeldMax + 1,
          "past the bound the oldest does not go");
    Keep(held, 5, false);
    Check(held.size() == kHeldMax && std::count_if(held.begin(), held.end(), [](Held const& h) { return !h.pull; }) == 1,
          "a creature decided again is kept twice");
}

// A pack of two melee and two casters spread within reach of each other: cover whichever member is pulled
void CaseShooters()
{
    struct Spawn
    {
        float x;
        bool ranged;
    };
    std::vector<Spawn> const pack = {{0.0f, false}, {4.0f, false}, {8.0f, true}, {11.0f, true}, {60.0f, true}};
    auto const around = [&pack](std::size_t pulled, bool casters)
    {
        std::vector<PackMember> members;
        for (std::size_t i = 0; i < pack.size(); ++i)
        {
            float const dist = pack[i].x > pack[pulled].x ? pack[i].x - pack[pulled].x : pack[pulled].x - pack[i].x;
            members.push_back({i == pulled, dist, 0.0f, casters && pack[i].ranged});
        }
        return Shooters(members, 12.0f, 10.0f);
    };
    for (std::size_t pulled = 0; pulled < 4; ++pulled)
    {
        Check(around(pulled, true) == std::vector<std::size_t>{2, 3},
              "pulled " + std::to_string(pulled) + ": the pack's casters are not both named");
        Check(around(pulled, false).empty(), "a pack of melee alone asks for cover");
    }
    Check(Shooters({{true, 0.0f, 0.0f, true}}, 12.0f, 10.0f).size() == 1, "a lone caster is not named");
    Check(Shooters({{true, 40.0f, 0.0f, true}}, 12.0f, 10.0f).size() == 1, "a formation member far off is not named");
    Check(Shooters({{false, 5.0f, -30.0f, true}}, 12.0f, 10.0f).empty(), "a caster on another floor is named");
}
}  // namespace

int main()
{
    CaseDecide();
    CaseKeep();
    CaseShooters();
    std::cout << "dc-way-pull-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
