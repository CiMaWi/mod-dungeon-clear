/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the left-behind rule (src/Ai/Dungeon/DungeonClear/Util/DcLeftBehindRules.h, dungeons WD20): a
// member that stands idle outside the leader's gate, out of combat, has its follow resumed first, then the party walks
// back to it in bounded steps that the gate re-measures; the stranded recovery's teleport is never reached when a
// step closes the gap, and still ends the wait when none can. Also the walk out's route builds (DcExitRules.h): a
// route lost while the member fought spends no build. Run by the hub's `node tools/selftests.js --repo
// <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcExitRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeftBehindRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcStrandedDecision.h"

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

using DcLeftBehindRules::Act;
using DcLeftBehindRules::Stray;

Stray Idle(float dist, float gate = 25.0f)
{
    Stray s;
    s.distToTank = dist;
    s.gateSpread = gate;
    return s;
}

// The leader's side over a run of 1 s ticks: the stray stands where the follower's own walk left it (the live case:
// it never moves again), each WalkBack moves the tank WalkBackYards towards it. Returns the tick the stranded
// recovery would teleport (-1: never within `ticks`); `closedAt` the tick the stray is back inside the gate.
// `reachable` false: the walk back cannot shorten the gap (no way to the member), the steps are spent in vain.
int Run(float dist, bool reachable, int ticks, int& closedAt, int& walkBacks)
{
    uint32_t idleSince = 0;
    uint32_t strandedSince = 0;
    uint32_t walkBackSince = 0;
    uint32_t steps = 0;
    closedAt = -1;
    walkBacks = 0;
    std::vector<DcStrandedDecision::OutSince> strandedOut;
    for (int t = 0; t <= ticks; ++t)
    {
        uint32_t const now = 1000 + static_cast<uint32_t>(t) * 1000;
        Stray s = Idle(dist);
        bool const outside = DcLeftBehindRules::Outside(s);
        idleSince = DcLeftBehindRules::NextIdleSince(idleSince, outside && !s.moving && !s.inCombat, false, now);
        s.idleMs = idleSince ? now - idleSince : 0;
        s.walkBacks = steps;
        s.sinceWalkBackMs = walkBackSince ? now - walkBackSince : UINT32_MAX;
        if (!outside && closedAt < 0)
            closedAt = t;
        if (DcLeftBehindRules::Decide(s, false) == Act::WalkBack)
        {
            ++steps;
            ++walkBacks;
            walkBackSince = now;
            if (reachable)
                dist -= DcLeftBehindRules::WalkBackYards(dist, s.gateSpread);
        }
        if (!outside)
            steps = 0;

        DcStrandedDecision::Inputs in;
        in.nowMs = now;
        in.lastProgressMs = now;  // a member's fight elsewhere keeps the no-progress clock young (the live case)
        in.maxSpread = 25.0f;
        strandedSince = DcStrandedDecision::NextStrandedSince(strandedSince, dist > in.maxSpread, false, now);
        in.strandedSinceMs = strandedSince;
        std::vector<DcStrandedDecision::Member> party(2);
        party[0].isBot = party[1].isBot = true;
        party[0].isAlive = party[1].isAlive = true;
        party[0].onMap = party[1].onMap = true;
        party[0].isTank = true;
        party[1].distToTank = dist;
        party[1].id = 1;
        DcStrandedDecision::NoteOut(in, party, strandedOut);
        if (DcStrandedDecision::Decide(in, party).recover)
            return t;
    }
    return -1;
}
}  // namespace

int main()
{
    // Who counts: outside the gate the leader enforces (the same 3D distance and spread), idle and out of combat.
    Check(!DcLeftBehindRules::Outside(Idle(24.0f)), "inside the gate: no stray");
    Check(DcLeftBehindRules::Outside(Idle(29.0f)), "29 yd against a 25 yd gate: a stray");
    Check(DcLeftBehindRules::Decide(Idle(51.0f), false) == Act::None, "idle clock not yet run: nothing");

    // The follower first: idle outside the gate past kResumeMs, out of combat, its follow resumes (its stale target
    // dropped), as the live strays stood silent with a target of the next pack after an attack's facing.
    Stray s = Idle(51.0f);
    s.idleMs = DcLeftBehindRules::kResumeMs;
    Check(DcLeftBehindRules::Decide(s, false) == Act::ResumeFollow, "idle past kResumeMs: the follow resumes");
    s.inCombat = true;
    Check(DcLeftBehindRules::Decide(s, false) == Act::None, "a member in a fight is no stray");
    s.inCombat = false;
    s.moving = true;
    Check(DcLeftBehindRules::Decide(s, false) == Act::None, "a member walking is no stray");
    s.moving = false;
    Check(DcLeftBehindRules::Decide(s, true) == Act::None, "the anchor's own fight: no stray");

    // Then the party walks back: idle past kWalkBackMs, a bounded step that stops inside the gate's reach.
    s.idleMs = DcLeftBehindRules::kWalkBackMs;
    Check(DcLeftBehindRules::Decide(s, false) == Act::WalkBack, "idle past kWalkBackMs: the party walks back");
    float const step = DcLeftBehindRules::WalkBackYards(51.0f, 25.0f);
    Check(step > 0.0f && step <= DcLeftBehindRules::kWalkBackStepYd, "a step is bounded");
    float const left = 30.0f - DcLeftBehindRules::WalkBackYards(30.0f, 25.0f);
    Check(left > 25.0f - DcLeftBehindRules::kGateMarginYd - 0.01f &&
              left < 25.0f - DcLeftBehindRules::kGateMarginYd + 0.01f,
          "a short gap: the step ends the margin inside the gate");
    Check(DcLeftBehindRules::WalkBackYards(20.0f, 25.0f) == 0.0f, "inside the gate: no step");
    s.walkBacks = 1;
    s.sinceWalkBackMs = DcLeftBehindRules::kWalkBackGapMs - 1;
    Check(DcLeftBehindRules::Decide(s, false) == Act::None, "between two steps the gate re-measures");
    s.sinceWalkBackMs = DcLeftBehindRules::kWalkBackGapMs;
    Check(DcLeftBehindRules::Decide(s, false) == Act::WalkBack, "the next step after the gap");
    s.walkBacks = DcLeftBehindRules::kMaxWalkBacks;
    Check(DcLeftBehindRules::Decide(s, false) == Act::None, "steps spent: the recovery's bound is the end");

    // Both before the recovery's bound (2 x the 60 s window).
    Check(DcLeftBehindRules::kResumeMs < DcLeftBehindRules::kWalkBackMs, "the follow resumes before the walk back");
    Check(DcLeftBehindRules::kWalkBackMs + DcLeftBehindRules::kMaxWalkBacks * DcLeftBehindRules::kWalkBackGapMs <
              60000u * DcStrandedDecision::kWaitBoundFactor,
          "every walk back is done before the recovery's bound");

    // The live shapes: 51, 55 and 69 yd idle at a 25 yd gate (WD20-i, ws-47-2 and replicas), 105 yd (another kind).
    for (float d : {29.0f, 51.0f, 55.0f, 69.0f})
    {
        int closed = 0;
        int walks = 0;
        int const tp = Run(d, true, 200, closed, walks);
        Check(tp < 0, "reachable stray at " + std::to_string(d) + " yd: no teleport");
        Check(closed > 0 && closed < 60, "reachable stray at " + std::to_string(d) + " yd: back inside within 60 s");
    }
    {
        int closed = 0;
        int walks = 0;
        int const tp = Run(105.0f, false, 200, closed, walks);
        Check(tp >= 120 && tp <= 122, "unreachable stray: the wait still ends at the recovery's bound");
        Check(walks == static_cast<int>(DcLeftBehindRules::kMaxWalkBacks), "unreachable stray: the steps are bounded");
    }

    // The idle clock: armed once outside idle, kept, cleared by a move, a fight or the anchor's fight.
    Check(DcLeftBehindRules::NextIdleSince(0, true, false, 5000) == 5000, "armed at the first idle tick");
    Check(DcLeftBehindRules::NextIdleSince(5000, true, false, 9000) == 5000, "kept while idle");
    Check(DcLeftBehindRules::NextIdleSince(5000, false, false, 9000) == 0, "cleared when the stray moves or fights");
    Check(DcLeftBehindRules::NextIdleSince(5000, true, true, 9000) == 0, "cleared by the anchor's fight");
    Check(DcLeftBehindRules::NextIdleSince(0, true, false, 0) == 1, "never 0 once armed");

    // The walk out (DcExitRules): a route lost while the member fought spends no build (wipe-229, WD20-i: both builds
    // lost to fights on the way, the member then stepped straight for the trigger and stood 185 yd short).
    Check(!DcExitRules::SpendsRouteBuild(true), "a route lost in a fight spends no build");
    Check(DcExitRules::SpendsRouteBuild(false), "a route lost without a fight spends one");

    // The stretch's row (WD20-ii): written only when the rule acted, named by how the wait ended.
    {
        DcLeftBehindRules::Stretch st;
        Check(!DcLeftBehindRules::RowDue(st), "no stretch: no row");
        st.member = 7;
        Check(!DcLeftBehindRules::RowDue(st), "a wait the member's own walk ended: no row");
        st.resumed = true;
        Check(DcLeftBehindRules::RowDue(st) && DcLeftBehindRules::EndOf(st) == DcLeftBehindRules::End::Resumed,
              "resumed and in: `left behind resumed`");
        st.walkBacks = 2;
        Check(DcLeftBehindRules::EndOf(st) == DcLeftBehindRules::End::WalkedBack,
              "a step back taken: `left behind walked_back`");
        Check(std::string(DcLeftBehindRules::EndWord(DcLeftBehindRules::End::Bound)) == "left behind bound",
              "the bound's word");
        st.stepMs = 10000;
        Check(DcLeftBehindRules::StepInFlight(st, true, 12000), "a step under way is ridden");
        Check(!DcLeftBehindRules::StepInFlight(st, false, 12000), "a leader standing still: the step is over");
        Check(!DcLeftBehindRules::StepInFlight(st, true, 10000 + DcLeftBehindRules::kWalkBackGapMs),
              "a step past its gap is over (the gate measures again)");
    }

    // What the resume ends on an idle member outside the gate (StaleOf).
    {
        using DcLeftBehindRules::Member;
        auto stale = [](bool inCombat, bool combatEngine, bool hasVictim, bool recall)
        {
            Member m;
            m.inCombat = inCombat;
            m.combatEngine = combatEngine;
            m.hasVictim = hasVictim;
            m.recallStoodDown = recall;
            return DcLeftBehindRules::StaleOf(m);
        };
        // WD20-ii run 1: combat engine, a victim 83-90 yd off, out of combat.
        Check(stale(false, true, true, false).attack && !stale(false, true, true, false).recall,
              "a stale attack (combat engine, victim) is ended");
        Check(stale(false, false, true, false).attack, "a victim alone is a stale attack");
        Check(stale(false, true, false, false).attack, "the combat engine alone is a stale attack");
        // WD20-ii run 4 (ws-47-2-r2): non-combat engine, no target, the camp recall stood down as a runaway.
        Check(stale(false, false, false, true).recall && !stale(false, false, false, true).attack,
              "a camp recall stood down is re-armed");
        Check(stale(false, true, true, true).attack && stale(false, true, true, true).recall,
              "both at once: both ended in one resume");
        Check(!stale(true, true, true, true).Any(), "a member in combat keeps its fight and its latch");
        Check(!stale(false, false, false, false).Any(), "an idle member with nothing stale: nothing to end");
    }

    // WJ7c's review: the leader's gate to a member at its meal.
    {
        using DcLeftBehindRules::GateFor;
        // Walks at 7 yd/s away from a member that sits, asked every 500 ms; a glide halts three ticks after the gate.
        auto const endsAt = [](bool atMeal)
        {
            float d = 10.0f;
            while (d <= GateFor(25.0f, atMeal, false))
                d += 3.5f;
            return d;
        };
        Check(endsAt(true) <= 25.0f, "the leader stops inside the gate of a member at its meal");
        Check(endsAt(false) > 25.0f, "a member on its feet keeps the plain gate");
        Check(GateFor(25.0f, true, true) == 25.0f, "measured from a camp: the plain gate");
        Check(GateFor(4.0f, true, false) == 2.0f, "a tight gate never closes for good: half of it at least");
    }

    std::cout << "dc-left-behind-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
