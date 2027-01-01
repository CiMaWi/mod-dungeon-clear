/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the run of a dungeon purpose's party (src/Ai/Dungeon/DungeonClear/Util/DcPartyRunRules.h,
// groups-3 GC14): a party of bots starts as before, a party with a person never without its word, a hold rests without
// an end and lifts only itself. Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>`
// (tests/selftests.json).
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcPartyRunRules.h"

using namespace DcPartyRunRules;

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

void CaseAccepts()
{
    Check(Accepts(false, true, false) && Accepts(true, true, false), "a party of bots starts from either side");
    Check(!Accepts(false, false, true), "a console verb started a run beside a player");
    Check(Accepts(true, false, true), "the purpose's own start is refused beside its person");
    Check(!Accepts(true, false, false), "a player's group without the purpose was started");
}

void CaseBots()
{
    for (int bits = 0; bits < 8; ++bits)
    {
        Party party{true, false, false, (bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0};
        Check(StepOf(party) == Step::Start, "a party of bots waits for something once all are in");
        party.allIn = false;
        Check(StepOf(party) == Step::None, "a party of bots started before all were in");
        party.started = true;
        Check(StepOf(party) == Step::Go, "a run of bots is held");
    }
}

void CasePerson()
{
    Check(StepOf({true, false, true, false, false, false}) == Step::None, "a run started without the person's word");
    Check(StepOf({true, false, true, true, false, false}) == Step::Start, "the person's word starts nothing");
    Check(StepOf({true, false, true, true, true, false}) == Step::None, "a run started while the person holds it");
    Check(StepOf({true, false, true, true, false, true}) == Step::None, "the driver leads though the person is first");
    Check(StepOf({false, false, true, true, false, false}) == Step::None, "a run started before all were in");
    Check(StepOf({false, true, true, false, true, false}) == Step::Hold, "a hold does not rest the run");
    Check(StepOf({false, true, true, false, false, false}) == Step::Go, "a run without a hold rests");
    Check(StepOf({false, true, true, true, false, true}) == Step::Hold, "the run goes on though the person goes first");
}

// The run's flags from tick to tick, as the pass, the trigger and the action set them
struct Run
{
    bool enabled = true;
    bool drain = false;
    bool held = false;
    bool leaderWaits = false;  // "wait here" said to the leader itself
    Pause pause = Pause::None;

    void Tick()
    {
        bool const holds = Held(held, leaderWaits);
        if (Pause const due = PauseDue(enabled, pause != Pause::None, drain, holds); due != Pause::None)
            pause = due;
        else if (GoesOn(enabled, pause != Pause::None, holds, pause == Pause::Person))
            pause = Pause::None;
    }
    void StopCalledOff()
    {
        drain = false;
        if (pause == Pause::Stop)
            pause = Pause::None;
    }
};

void CaseHold()
{
    Run run;
    run.Tick();
    Check(run.pause == Pause::None, "a run pauses for nothing");
    run.held = true;
    for (int tick = 0; tick < 1000; ++tick)
        run.Tick();
    Check(run.pause == Pause::Person, "a hold ends by itself");
    run.held = false;
    run.Tick();
    Check(run.pause == Pause::None, "the run does not go on at the person's word");

    // A server stop meets the person's hold: each lifts its own only
    run.held = true;
    run.Tick();
    run.drain = true;
    run.Tick();
    run.StopCalledOff();
    run.Tick();
    Check(run.pause == Pause::Person, "the stop's end lifts the person's hold");
    run.drain = true;
    run.held = false;
    run.Tick();
    run.Tick();
    Check(run.pause == Pause::Stop, "the person's word starts a run the stop holds");
    run.held = true;
    run.StopCalledOff();
    run.Tick();
    Check(run.pause == Pause::Person, "a hold said during a stop is lost with it");

    Check(!GoesOn(true, true, false, false), "a door's or a wipe's pause ends with no hold of the person");
    Check(!GoesOn(false, true, false, true), "a run that ended goes on");
    Check(PauseDue(false, false, true, true) == Pause::None, "a run that is off pauses");
}

// The leader told to "wait here" holds the run in every group, whatever its purpose writes each second
void CaseLeaderWaits()
{
    Run run;
    run.leaderWaits = true;
    run.Tick();
    Check(run.pause == Pause::Person, "a waiting leader's run goes on");
    run.held = false;  // the once-a-second pass of a purpose without a hold
    run.Tick();
    Check(run.pause == Pause::Person, "the purpose's pass lifts the leader's own wait");
    run.leaderWaits = false;
    run.Tick();
    Check(run.pause == Pause::None, "the called leader does not go on");

    run.held = true;
    run.leaderWaits = true;
    run.Tick();
    run.leaderWaits = false;
    run.Tick();
    Check(run.pause == Pause::Person, "the leader's call lifts the person's hold of the run");
}
}  // namespace

int main()
{
    CaseAccepts();
    CaseBots();
    CasePerson();
    CaseHold();
    CaseLeaderWaits();
    std::cout << "dc-party-run-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
