/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the party's way out after a finished run (src/Ai/Dungeon/DungeonClear/Util/DcWalkOutRules.h,
// dungeons WD25-i, WD.39): the leader chooses the door once, the run goes on to it as its last leg, the run ends at
// the door, every member steps out by the leader's door, and a member that dies on its way and releases outside still
// writes its one `leave` row. Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>`
// (tests/selftests.json).
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcWalkOutRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"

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

bool Same(char const* a, char const* b) { return a && b && std::strcmp(a, b) == 0; }

using namespace DcWalkOutRules;

void Units()
{
    // The leader's one choice: the shortest complete route; a nearer door the navmesh does not join loses.
    Check(ChooseDoor({{11, false, 120.0f}, {22, true, 2100.0f}}) == 22, "a partial route to the nearer door loses");
    Check(ChooseDoor({{11, true, 900.0f}, {22, true, 400.0f}}) == 22, "the shorter of two complete routes");
    Check(ChooseDoor({{11, false, 100.0f}, {22, false, 50.0f}}) == 0, "no complete route: no way out of the party's");
    Check(ChooseDoor({}) == 0, "no door on the map");
    Check(AsksMembers(0) && !AsksMembers(22), "the members' routes only while no door is found");
    Check(ReachesDoor(true, true, 500.0f, 0.0f, false), "a complete route reaches its door");
    Check(ReachesDoor(false, true, 9.0f, 10.0f, false) && ReachesDoor(false, true, 9.0f, 0.0f, false),
          "a partial route ending beside the trigger reaches it");
    Check(!ReachesDoor(false, true, 185.0f, 10.0f, false) && !ReachesDoor(false, true, 21.0f, 10.0f, false),
          "a partial route ending away from the trigger does not");
    Check(!ReachesDoor(false, false, 0.0f, 10.0f, false), "no route at all does not");
    // WD25-ii: a route through a shut door the party cannot open reaches nothing (end-90: the complete 560 yd route
    // to the back door crossed a keyed door; the 1432 yd route to the front door is the party's way out).
    Check(!ReachesDoor(true, true, 0.0f, 12.0f, true) && !ReachesDoor(false, true, 3.0f, 10.0f, true),
          "a route through a door the party cannot open does not reach its door");
    Check(ChooseDoor({{525, ReachesDoor(true, true, 0.0f, 12.0f, true), 560.0f},
                      {322, ReachesDoor(true, true, 0.0f, 14.0f, false), 1432.0f}}) == 322,
          "the door behind a shut door loses to the longer open way");

    // WD25-iii: a member's last yards. Beside the trigger with no complete route (ws-229lbrs-7-r3: the mesh ended
    // 9-12 yd short of trigger 1470, radius 10, its centre 2.6 yd above the floor; the pathed step was refused and the
    // member stood until its walk went overdue) the member steps straight in on its own floor.
    Check(StepsStraight(false, 12.0f, 2.6f, 10.0f), "a partial route 12 yd from a 10 yd trigger: straight in");
    Check(StepsStraight(false, 20.0f, 0.0f, 10.0f), "the radius plus the arrival radius: straight in");
    Check(!StepsStraight(false, 21.0f, 0.0f, 10.0f), "farther than that: the pathed step");
    Check(!StepsStraight(true, 12.0f, 2.6f, 10.0f), "a complete route: the route goes in");
    Check(!StepsStraight(false, 15.0f, 12.0f, 10.0f), "another floor (a step on its own floor stays outside): pathed");
    Check(!StepsStraight(false, 5.0f, 0.0f, 0.0f), "a box trigger (no radius): the pathed step");

    // WD25-ii: the run's doors are the zone lines that lead out of instances (229: the trigger into a raid lies near
    // an arrival from that raid and was taken as the party's door, 860-2331 yd through closed doors).
    using Lines = std::vector<ZoneLine>;
    using Picks = std::vector<size_t>;
    Check(DoorsOf(Lines{{true, false}, {true, true}, {false, false}}) == Picks{0},
          "a line into another instance is no door; one far from every arrival neither");
    Check(DoorsOf(Lines{{false, false}, {true, true}}) == Picks{0},
          "none leading out lies near an arrival: every line leading out");
    Check(DoorsOf(Lines{{true, true}, {false, true}}) == Picks{0},
          "only lines into instances: those near an arrival (no door lost)");
    Check(DoorsOf(Lines{{false, false}, {false, false}}) == (Picks{0, 1}), "none near an arrival: all");
    Check(DoorsOf(Lines{}).empty(), "no zone line on the map");

    // The run's end: the way out first for an all-bot party with a door, the end at the door.
    Check(OnAllCleared(Stage::NotStarted, Decides::Bots, 22) == AtAllCleared::StartWayOut, "the way out begins");
    Check(OnAllCleared(Stage::NotStarted, Decides::Bots, 0) == AtAllCleared::End,
          "no door: the run ends where it stands");
    Check(OnAllCleared(Stage::NotStarted, Decides::Person, 22) == AtAllCleared::StayWithPerson &&
              OnAllCleared(Stage::NotStarted, Decides::Person, 0) == AtAllCleared::StayWithPerson,
          "with a player the run ends and the party stays, door or none");
    Check(OnAllCleared(Stage::Walking, Decides::Person, 0) == AtAllCleared::Wait &&
              OnAllCleared(Stage::Ended, Decides::Person, 22) == AtAllCleared::End,
          "a player that joins on the way out changes nothing");
    Check(OnAllCleared(Stage::Walking, Decides::Bots, 0) == AtAllCleared::Wait, "on the way: the run does not end");
    Check(OnAllCleared(Stage::Ended, Decides::Bots, 22) == AtAllCleared::End, "at the door (or overdue): the run ends");
    Check(AsksDoor(Stage::NotStarted, Decides::Bots), "the door is asked for once, at the start");
    Check(!AsksDoor(Stage::Walking, Decides::Bots) && !AsksDoor(Stage::Ended, Decides::Bots) &&
              !AsksDoor(Stage::NotStarted, Decides::Person),
          "no path build on the way, at the end or for a party with a player");

    // The run's target while walking: the anchor until it is reached or the leg is overdue.
    uint32_t const budget = LegBudgetMs(2000.0f);
    Check(budget >= DcExitRules::WalkDeadlineMs(2000.0f), "the leg's bound is no shorter than a walk's");
    Check(LegBudgetMs(1.0e6f) == LegBudgetMs(5000.0f) && LegBudgetMs(-5.0f) == LegBudgetMs(0.0f), "bound clamped");
    Check(OnNextTarget(Stage::Walking, false, 1000, budget) == Target::Anchor, "walking: the door is the target");
    Check(OnNextTarget(Stage::Walking, true, 1000, budget) == Target::Reached, "the anchor latched: reached");
    Check(OnNextTarget(Stage::Walking, false, budget + 1, budget) == Target::Overdue, "past the bound: overdue");
    Check(OnNextTarget(Stage::NotStarted, false, 0, budget) == Target::None, "not started: the roster decides");
    Check(OnNextTarget(Stage::Ended, false, 0, budget) == Target::None, "ended: the roster decides");

    // Members take the leader's door.
    Check(MemberDoor(22, 11) == 22, "the leader's door over the member's own nearest");
    Check(MemberDoor(0, 11) == 11, "no door of the leader's: the member's own");

    // The leave row.
    Check(!LeaveTicks(true, false), "a dead member's leave does not tick");
    Check(LeaveTicks(true, true) && !LeaveTicks(false, true), "a living member with a way out ticks");
    Check(Same(LeaveRowWord(DcExitRules::Way::Walk, true), "leave walk"), "walked out");
    Check(Same(LeaveRowWord(DcExitRules::Way::Walk, false), "leave released"), "died on the way, released");
    Check(Same(LeaveRowWord(DcExitRules::Way::None, false), "leave released"), "died before its first leave tick");
    Check(LeaveRowWord(DcExitRules::Way::None, true) == nullptr, "alive outside with no way of its own: no row");
}

// === Generated orderings: a party of five from its last boss to outside ===
// A model of the wiring (DungeonClearDisableOnClearedAction, NextDungeonBossValue, BeginLeaving, the leave action and
// DcStrategyGate's strip): the owner's all-cleared and next-target ticks, members dying (rezzed on the way while the
// run lives, released after it ended), members stepping out, in a generated interleaving. Invariants: one door
// decision per run, one run end, the end only after the way out ended, every member handed a way out writes exactly
// one `leave` row (released when dead), and every member leaves by the leader's door.
enum class Pos : uint8_t
{
    Alive,
    Dead,
    Ghost,
};

struct Member
{
    Pos pos = Pos::Alive;
    bool exit = false;
    bool outside = false;
    int rows = 0;
    uint32_t door = 0;
    DcExitRules::Way way = DcExitRules::Way::None;
};

bool NoExitLeft(std::array<Member, 5> const& party)
{
    for (Member const& m : party)
        if (m.exit)
            return false;
    return true;
}

void Orderings()
{
    std::mt19937 rng(20261220u);
    int runs = 0;
    for (int seed = 0; seed < 4000; ++seed)
    {
        bool const allBots = (seed % 7) != 0;
        Decides const decides = allBots ? Decides::Bots : Decides::Person;
        bool const doorExists = (seed % 11) != 0;
        bool const overdue = (seed % 13) == 0;
        std::array<Member, 5> party{};
        Leg leg;
        int decisions = 0;
        int ends = 0;
        bool endedWhileWalking = false;
        uint32_t clock = 0;
        bool latched = false;
        uint32_t runDoor = 0;
        for (int step = 0; step < 400 && !(ends && NoExitLeft(party)); ++step)
        {
            clock += 1000u + rng() % 4000u;
            switch (rng() % 6)
            {
                case 0:  // the owner's all-cleared tick (only once the roster is empty, i.e. not while walking)
                {
                    if (ends)
                        break;
                    uint32_t door = 0;
                    if (AsksDoor(leg.stage, decides))
                        door = ChooseDoor({{11, false, 150.0f}, {doorExists ? 22u : 33u, doorExists, 1900.0f}});
                    switch (OnAllCleared(leg.stage, decides, door))
                    {
                        case AtAllCleared::StartWayOut:
                            ++decisions;
                            leg.stage = Stage::Walking;
                            leg.door = door;
                            leg.sinceMs = clock;
                            leg.budgetMs = LegBudgetMs(1900.0f);
                            break;
                        case AtAllCleared::Wait:
                            break;
                        case AtAllCleared::StayWithPerson:
                        case AtAllCleared::End:
                        {
                            if (leg.stage == Stage::Walking)
                                endedWhileWalking = true;
                            ++ends;
                            runDoor = leg.door;
                            leg = Leg{};
                            for (Member& m : party)
                                if (m.pos == Pos::Alive && !m.outside)
                                {
                                    m.exit = true;
                                    m.door = MemberDoor(runDoor, 11);
                                }
                            break;
                        }
                    }
                    break;
                }
                case 1:  // the owner's next-target tick
                {
                    uint32_t const elapsed = overdue ? leg.budgetMs + 1 : clock - leg.sinceMs;
                    Target const t = OnNextTarget(leg.stage, latched, elapsed, leg.budgetMs);
                    if (t == Target::Reached || t == Target::Overdue)
                        leg.stage = Stage::Ended;
                    break;
                }
                case 2:  // the party arrives at the anchor (it latches)
                    if (leg.stage == Stage::Walking)
                        latched = true;
                    break;
                case 3:  // a member dies
                {
                    Member& m = party[rng() % party.size()];
                    if (m.pos == Pos::Alive && !m.outside)
                        m.pos = Pos::Dead;
                    break;
                }
                case 4:  // a dead member: rezzed by the party while the run lives, else released (the ghost is outside)
                {
                    Member& m = party[rng() % party.size()];
                    if (m.pos != Pos::Dead)
                        break;
                    if (!ends)
                        m.pos = Pos::Alive;
                    else
                    {
                        m.pos = Pos::Ghost;
                        if (m.exit)
                        {
                            if (char const* word = LeaveRowWord(m.way, false))
                                m.rows += Same(word, "leave released") ? 1 : 100;
                            m.exit = false;
                        }
                        m.outside = true;
                    }
                    break;
                }
                default:  // a member's leave tick: a living member steps out by its door
                {
                    Member& m = party[rng() % party.size()];
                    if (!LeaveTicks(m.exit, m.pos == Pos::Alive))
                        break;
                    m.way = DcExitRules::Way::Walk;
                    if (m.door != MemberDoor(runDoor, 11))
                        m.rows += 1000;
                    if (LeaveRowWord(m.way, true))
                        ++m.rows;
                    m.exit = false;
                    m.outside = true;
                    break;
                }
            }
        }
        if (!ends)
            continue;
        ++runs;
        std::string const tag = " (seed " + std::to_string(seed) + ")";
        Check(ends == 1, "one run end" + tag);
        Check(!endedWhileWalking, "the run never ends while the party is on its way out" + tag);
        Check(decisions == ((allBots && doorExists) ? 1 : 0), "one door decision per all-bot run with a door" + tag);
        if (allBots && doorExists)
            Check(runDoor == 22, "the leader's door is the complete route" + tag);
        for (Member const& m : party)
            Check(m.rows == (m.door || m.rows ? 1 : 0) && m.rows < 2, "each member handed a way out: one row" + tag);
    }
    Check(runs > 1000, "enough generated runs reached their end");
}

// === After a wipe that ends the run (WD25-i round 2) ===
void WipeUnits()
{
    Check(OnWipeDecided(false, false, Stage::NotStarted, true) == AtWipe::Retry, "a first wipe: the hold, the retry");
    Check(OnWipeDecided(false, false, Stage::Walking, true) == AtWipe::Retry, "a first wipe on a leg: a retry too");
    Check(OnWipeDecided(true, false, Stage::NotStarted, true) == AtWipe::HoldThenLeave,
          "the run's ending wipe: the party regroups, then leaves together");
    Check(OnWipeDecided(true, true, Stage::NotStarted, true) == AtWipe::EndNow &&
              OnWipeDecided(false, true, Stage::NotStarted, true) == AtWipe::EndNow,
          "any wipe in the ending hold: the run ends now");
    Check(OnWipeDecided(true, false, Stage::Walking, true) == AtWipe::EndNow, "an ending wipe on a leg: ends now");
    Check(OnWipeDecided(true, false, Stage::NotStarted, false) == AtWipe::EndNow, "a player in the party decides");

    Check(OnHoldStep(false, false, true, Stage::NotStarted, true, 0) == AfterHold::Wait, "regrouping: wait");
    Check(OnHoldStep(true, false, false, Stage::NotStarted, true, 22) == AfterHold::Retry, "all back: the retry");
    Check(OnHoldStep(true, false, true, Stage::NotStarted, true, 22) == AfterHold::LeaveTogether,
          "all back after the ending wipe: the way out");
    Check(OnHoldStep(false, true, false, Stage::NotStarted, true, 22) == AfterHold::LeaveTogether,
          "members missing past the deadline: those inside leave together");
    Check(OnHoldStep(true, false, true, Stage::NotStarted, true, 0) == AfterHold::End, "no door: the run ends there");
    Check(OnHoldStep(false, true, false, Stage::Walking, true, 22) == AfterHold::End,
          "members missing in a hold on a leg: the run ends, no second leg");
    Check(AsksDoorAfterHold(true, false, true, Stage::NotStarted, true) &&
              !AsksDoorAfterHold(true, false, false, Stage::NotStarted, true) &&
              !AsksDoorAfterHold(false, false, true, Stage::NotStarted, true) &&
              !AsksDoorAfterHold(false, true, false, Stage::Walking, true),
          "the door is asked only when the run ends at the hold, before any leg");
    Check(RosterDone(Stage::Ended, LegEnd::WipedOut) && !RosterDone(Stage::Walking, LegEnd::WipedOut) &&
              !RosterDone(Stage::Ended, LegEnd::Done),
          "a wiped run's leg ended: the roster answers none, the all-cleared tick ends the run");
    Check(RosterDone(Stage::Ended, LegEnd::ShortHanded) && !RosterDone(Stage::Walking, LegEnd::ShortHanded),
          "a short-handed run's leg ended: the same");
}

// A model of the wiring (DcWipeActions' wipe decision and hold, DungeonClearDisableOnClearedAction,
// NextDungeonBossValue): wipes at one of two places (DcWipeRules::OnWipe), hold steps, the roster cleared, arrival and
// overdue, in generated order. Invariants: the run ends once; at most one leg; a leg after a wipe only from a hold
// whose wipe ended the run or whose members stayed missing; a run whose ending wipe found a door ends at the door with
// `wiped_out`; once the events stop (all back, at the door) the run has ended whenever a wipe ended it.
void WipeOrderings()
{
    std::mt19937 rng(20261220u);
    int runs = 0;
    for (int trial = 0; trial < 4000; ++trial)
    {
        bool const allBots = (rng() % 5) != 0;
        uint32_t const doorFound = (rng() % 4) ? 22u : 0u;
        DcWipeRules::Count count;
        Stage stage = Stage::NotStarted;
        LegEnd legEnd = LegEnd::Done;
        bool hold = false;
        bool holdEndsRun = false;
        bool endingWipeSeen = false;
        int ends = 0;
        int legs = 0;
        int wipedLegs = 0;
        bool endedWiped = false;
        bool cleared = false;
        auto endRun = [&](bool wiped)
        {
            ++ends;
            endedWiped = wiped;
            hold = false;
        };
        auto holdStep = [&](bool retryDue, bool missing)
        {
            uint32_t const door = AsksDoorAfterHold(retryDue, missing, holdEndsRun, stage, allBots) ? doorFound : 0u;
            switch (OnHoldStep(retryDue, missing, holdEndsRun, stage, allBots, door))
            {
                case AfterHold::Retry:
                    hold = false;
                    break;
                case AfterHold::LeaveTogether:
                    Check(holdEndsRun || missing, "a leg after a wipe only when the run ends there");
                    hold = false;
                    stage = Stage::Walking;
                    legEnd = LegEnd::WipedOut;
                    ++legs;
                    ++wipedLegs;
                    break;
                case AfterHold::End:
                    endRun(true);
                    break;
                default:
                    break;
            }
        };
        auto allClearedTick = [&]()
        {
            // the trigger fires when the roster answers none: cleared, or a wiped run's leg ended
            bool const rosterNone = (cleared && stage != Stage::Walking) || RosterDone(stage, legEnd);
            if (!rosterNone || hold)
                return;
            Decides const decides = allBots ? Decides::Bots : Decides::Person;
            uint32_t const door = AsksDoor(stage, decides) ? doorFound : 0u;
            switch (OnAllCleared(stage, decides, door))
            {
                case AtAllCleared::StartWayOut:
                    stage = Stage::Walking;
                    legEnd = LegEnd::Done;
                    ++legs;
                    break;
                case AtAllCleared::StayWithPerson:
                case AtAllCleared::End:
                    endRun(legEnd == LegEnd::WipedOut);
                    break;
                default:
                    break;
            }
        };
        for (int step = 0; step < 30 && ends == 0; ++step)
        {
            switch (rng() % 6)
            {
                case 0:
                {
                    bool const end = DcWipeRules::OnWipe(count, 1 + rng() % 2) == DcWipeRules::Next::End;
                    switch (OnWipeDecided(end, hold && holdEndsRun, stage, allBots))
                    {
                        case AtWipe::Retry:
                            hold = true;
                            holdEndsRun = false;
                            break;
                        case AtWipe::HoldThenLeave:
                            endingWipeSeen = true;
                            hold = true;
                            holdEndsRun = true;
                            break;
                        case AtWipe::EndNow:
                            Check((hold && holdEndsRun) || (end && (stage != Stage::NotStarted || !allBots)),
                                  "a wipe ends the run at once only in the ending hold, on a leg or with a player");
                            endRun(true);
                            break;
                    }
                    break;
                }
                case 1:
                    if (hold)
                        holdStep(true, false);
                    break;
                case 2:
                    if (hold)
                        holdStep(false, (rng() % 3) == 0);
                    break;
                case 3:
                    if (!hold && stage == Stage::NotStarted && (rng() % 3) == 0)
                        cleared = true;
                    break;
                default:
                    if (!hold && stage == Stage::Walking)
                        stage = Stage::Ended;  // reached or overdue
                    break;
            }
            if (ends == 0)
                allClearedTick();
        }
        // The events stop: everyone back, the party at its door.
        for (int settle = 0; settle < 4 && ends == 0; ++settle)
        {
            if (hold)
                holdStep(true, false);
            if (stage == Stage::Walking)
                stage = Stage::Ended;
            allClearedTick();
        }
        Check(ends <= 1, "the run ends once");
        Check(legs <= 1, "at most one leg");
        Check(wipedLegs == 0 || endedWiped || ends == 0, "a wiped run's leg ends the run wiped out");
        if (endingWipeSeen)
            Check(ends == 1, "a run whose wipe ended it has ended once the party is back and at its door");
        if (endingWipeSeen && allBots && doorFound && wipedLegs == 1)
            Check(endedWiped, "the ending wipe's way out ends `wiped_out` at the door");
        ++runs;
    }
    Check(runs == 4000, "every generated ordering ran");
}
}  // namespace

int main()
{
    Units();
    Orderings();
    WipeUnits();
    WipeOrderings();
    std::cout << "dc-walk-out-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
