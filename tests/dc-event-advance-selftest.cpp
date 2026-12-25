/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of DungeonEventExecutor::Advance, the executor's side of the rule for a failing event step
// (dungeons WD18): its text is cut from src/Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.cpp by the manifest's
// `extract` and compiled in, so this runs the shipped function. A step that times out, reports Failed or Blocked, or
// trips the no-progress backstop is run once more with fresh clocks, then a required event returns Failed and an
// optional one Dropped; the retried step done releases the retry; no step gets a third attempt; the escort step
// keeps its own watchdog. Also WaitStepDone and EventBuilder::WaitForInstanceData (dungeons 3 WF11c, upstream #75): a
// wait ends at its phase or its deadline and never by a timeout, neither here nor in the section fixture. Also the
// leader's side of a verified crossing (WF11a, upstream #72): a jump that never lands ends the event, as WD18 asks.
// Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (from the repo root).
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcPartyWideChain.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSectionStartRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.h"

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

DungeonEvent Event(bool required, uint32 stepTimeoutMs, size_t steps = 1,
                   EventStepKind kind = EventStepKind::WaitForSpawn)
{
    DungeonEvent ev;
    ev.id = 1;
    ev.required = required;
    for (size_t i = 0; i < steps; ++i)
    {
        EventStep s;
        s.kind = kind;
        s.timeoutMs = stepTimeoutMs;
        ev.steps.push_back(s);
    }
    return ev;
}

DungeonEventProgress Started(uint32 now)
{
    DungeonEventProgress p;
    p.BeginEvent(1, now);
    return p;
}

using Out = EventDriveOutcome;
using R = StepResult;
}  // namespace

int main()
{
    // The prefix of the extract declares the backstop factor; it has to be the shipped one.
    {
        std::ifstream f("src/Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.cpp");
        std::stringstream ss;
        ss << f.rdbuf();
        Check(ss.str().find("constexpr uint32 DC_EVENT_NO_PROGRESS_FACTOR = 3;") != std::string::npos,
              "the shipped no-progress factor is 3, as the extract's prefix says");
    }

    // A required step that runs past its timeout: retried once with fresh clocks, then the event fails.
    {
        DungeonEvent ev = Event(true, 5000);
        DungeonEventProgress p = Started(1000);
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 3000, 30000) == Out::Running, "before the timeout");
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 7000, 30000) == Out::Running, "timeout: retried");
        Check(p.stepIndex == 0 && p.stepStartMs == 7000 && p.progressMs == 7000 && p.retry.step == 0,
              "the retry is the same step, its clocks re-stamped");
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 11000, 30000) == Out::Running,
              "the retry gets a whole timeout");
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 12000, 30000) == Out::Failed,
              "the retry times out: a required event fails");
        Check(p.retry.step == -1, "the give-up releases the retry");
    }

    // The same for an optional event: Dropped, never Stalled or Skipped.
    {
        DungeonEvent ev = Event(false, 5000);
        DungeonEventProgress p = Started(0);
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 5000, 30000) == Out::Running, "optional: retried");
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 10000, 30000) == Out::Dropped,
              "optional: the retry times out, the event is dropped");
    }

    // The default timeout applies to a step without its own.
    {
        DungeonEvent ev = Event(true, 0);
        DungeonEventProgress p = Started(0);
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 2000, 3000) == Out::Running, "default: before");
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 3000, 3000) == Out::Running && p.retry.step == 0,
              "default: retried at 3000");
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 6000, 3000) == Out::Failed, "default: failed");
    }

    // Blocked and Failed results end at once on the second report, required or optional.
    {
        DungeonEvent req = Event(true, 5000, 1, EventStepKind::Custom);
        DungeonEventProgress p = Started(0);
        Check(DungeonEventExecutor::Advance(req, p, R::Blocked, 0, 30000) == Out::Running, "blocked: retried");
        Check(DungeonEventExecutor::Advance(req, p, R::Blocked, 100, 30000) == Out::Failed, "blocked twice: failed");

        DungeonEvent opt = Event(false, 5000, 1, EventStepKind::Custom);
        DungeonEventProgress q = Started(0);
        Check(DungeonEventExecutor::Advance(opt, q, R::Failed, 0, 30000) == Out::Running, "failed: retried");
        Check(DungeonEventExecutor::Advance(opt, q, R::Failed, 100, 30000) == Out::Dropped,
              "optional failed twice: dropped");
    }

    // The retried step done is progress: the retry is released and a later step gets its own.
    {
        DungeonEvent ev = Event(true, 5000, 2);
        DungeonEventProgress p = Started(0);
        DungeonEventExecutor::Advance(ev, p, R::Running, 5000, 30000);
        Check(DungeonEventExecutor::Advance(ev, p, R::Done, 6000, 30000) == Out::Running && p.stepIndex == 1 &&
                  p.retry.step == -1,
              "the retried step done: on to step 1, the retry released");
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 11000, 30000) == Out::Running && p.retry.step == 1,
              "step 1 times out: its own retry");
        Check(DungeonEventExecutor::Advance(ev, p, R::Done, 12000, 30000) == Out::Completed,
              "step 1 done on its retry: the event completes");
    }

    // A step whose own clock keeps being re-stamped (a rewind that forges stepStartMs) never reaches its timeout; the
    // no-progress backstop catches it: one retry, then the event fails, with the replayed step 0 keeping the retry.
    {
        DungeonEvent ev = Event(true, 30000, 2, EventStepKind::MoveTo);
        DungeonEventProgress p = Started(0);
        DungeonEventExecutor::Advance(ev, p, R::Done, 0, 30000);
        int fails = 0;
        int retries = 0;
        uint32 now = 0;
        for (int i = 0; i < 400 && fails == 0; ++i)
        {
            now += 2000;
            int32 const before = p.retry.step;
            p.stepStartMs = now;
            Out const out = DungeonEventExecutor::Advance(ev, p, R::Running, now, 30000);
            if (out == Out::Failed)
                ++fails;
            else if (before < 0 && p.retry.step >= 0)
            {
                ++retries;
                p.stepIndex = 0;  // a replay of step 0, as after a rewind
                DungeonEventExecutor::Advance(ev, p, R::Done, now, 30000);
                Check(p.stepIndex == 1 && p.retry.step == 1, "the replayed step 0 keeps the retry of step 1");
            }
            Check(out != Out::Stalled, "the backstop never stalls");
        }
        Check(retries == 1 && fails == 1, "the backstop: one retry, then failed");
        Check(now <= 2u * 90000u + 4000u, "the backstop ends within two of its spans");
    }

    // The escort step owns its liveness: never retried or failed by Advance's clocks.
    {
        DungeonEvent ev = Event(true, 0, 1, EventStepKind::EscortCreature);
        DungeonEventProgress p = Started(0);
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 10u * 60u * 1000u, 30000) == Out::Running &&
                  p.retry.step == -1,
              "escort: no retry far past any timeout");
    }

    // The failure's reason (dungeons WE14): the reason the step named in the failing attempt, else how it failed; a
    // retry's failure carries the retried attempt's reason, not the first one's.
    {
        using DcEventStallRules::Reason;
        DungeonEvent ev = Event(true, 5000, 1, EventStepKind::Custom);
        DungeonEventProgress p = Started(0);
        p.stepReason = Reason::NoTarget;
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 5000, 30000) == Out::Running &&
                  p.failReason == Reason::NoTarget,
              "a timeout with the step's reason: the reason");
        p.stepReason = Reason::CastStarted;
        Check(DungeonEventExecutor::Advance(ev, p, R::Running, 10000, 30000) == Out::Failed &&
                  p.failReason == Reason::CastStarted,
              "the retry's failure carries the retried attempt's reason");

        DungeonEventProgress q = Started(0);
        Check(DungeonEventExecutor::Advance(ev, q, R::Running, 5000, 30000) == Out::Running &&
                  q.failReason == Reason::Timeout,
              "a timeout with no reason of the step: timeout");
        Check(DungeonEventExecutor::Advance(ev, q, R::Blocked, 5100, 30000) == Out::Failed &&
                  q.failReason == Reason::Blocked,
              "blocked with no reason of the step: blocked");

        DungeonEventProgress b = Started(0);
        b.stepStartMs = 14000;  // the step itself well inside its timeout, the event's progress clock not
        Check(DungeonEventExecutor::Advance(ev, b, R::Running, 15001, 30000) == Out::Running &&
                  b.failReason == Reason::NoProgress,
              "the backstop with no reason of the step: no_progress");
        DungeonEventProgress c = Started(0);
        c.stepReason = Reason::Casting;
        DungeonEventExecutor::Advance(ev, c, R::Running, 5000, 30000);
        c.BeginEvent(2, 6000);
        Check(c.failReason == Reason::None && c.stepReason == Reason::None, "a new event clears the reasons");
    }

    // A plain wait reads no instance data: it ends at its duration.
    {
        DungeonEvent const ev = EventBuilder(0, 1, "e").Wait(10000).Build();
        Check(!DungeonEventExecutor::WaitStepDone(ev.steps[0], 9999, 100) &&
                  DungeonEventExecutor::WaitStepDone(ev.steps[0], 10000, 0),
              "a plain wait ends at its duration only");
    }

    // A wait for a phase ends when the phase is reached, or at its deadline.
    {
        DungeonEvent const ev = EventBuilder(0, 1, "e").WaitForInstanceData(0, 9, 15000).Build();
        EventStep const& s = ev.steps[0];
        Check(!DungeonEventExecutor::WaitStepDone(s, 0, 8) && !DungeonEventExecutor::WaitStepDone(s, 14999, 8),
              "before the phase and the deadline: waiting");
        Check(DungeonEventExecutor::WaitStepDone(s, 0, 9) && DungeonEventExecutor::WaitStepDone(s, 0, 12),
              "the phase or a later one: done at once");
        Check(DungeonEventExecutor::WaitStepDone(s, 15000, 8), "the deadline: done without the phase");
        Check(!DcSectionStartRules::DriveStepTimedOut(s.durationMs, s.timeoutMs),
              "the section fixture's timeout does not end the step at its deadline");

        // A phase that never comes, driven tick by tick with a shorter default timeout: no retry, no failure.
        DungeonEventProgress p = Started(0);
        Out out = Out::Running;
        uint32 now = 0;
        for (; out == Out::Running && now < 60000; now += 250)
            out = DungeonEventExecutor::Advance(
                ev, p, DungeonEventExecutor::WaitStepDone(s, now, 8) ? R::Done : R::Running, now, 5000);
        Check(out == Out::Completed && now == 15250 && p.retry.step == -1, "the event goes on at the deadline");
    }

    // A verified crossing whose leader never lands: the step runs twice, then the required event fails; no stall.
    {
        DungeonEvent const ev = Event(true, 45000, 1, EventStepKind::Jump);
        EventStep const& s = ev.steps[0];
        DungeonEventProgress p = Started(0);
        DcChainState st;
        st.BeginStep(0);
        Out out = Out::Running;
        uint32 now = 0;
        for (; out == Out::Running && now < 300000; now += 250)
        {
            if (DcPartyWideChain::CheckVerifiedStep(st, s, now, 6000, false) !=
                DcPartyWideChain::StepOutcome::Stalled)
                continue;  // the action owns the tick
            st.stalled = true;
            p.stepStartMs = p.progressMs = now;  // Drive's rebase after a gap
            out = DungeonEventExecutor::Advance(
                ev, p, DcPartyWideChain::TakeStall(st, now) ? R::Blocked : R::Running, now, 30000);
            Check(!st.stalled && st.stepStartMs == now, "a stall is taken once, the next attempt has fresh clocks");
        }
        Check(out == Out::Failed && now == 90250, "a leader who never lands: two attempts, then the event fails");
        Check(!DcPartyWideChain::TakeStall(st, now), "no stall is left over");
    }

    // A wait the drive path hands over (dungeons WJ10): however long the path held the tick, the failure belongs to the
    // step it waited in, the retry clears the path's clocks, and the second one ends the event. RunStep's part (the
    // step reports Failed for the handed reason) is played here.
    for (EventStepKind const kind : {EventStepKind::EscortCreature, EventStepKind::KillCreature})
    {
        DungeonEvent const ev = Event(true, 30000, 3, kind);
        DungeonEventProgress p = Started(0);
        p.stepIndex = p.maxStepIndex = 1;
        using DcEventStallRules::Reason;
        for (int attempt = 1; attempt <= 2; ++attempt)
        {
            uint32 const now = 1000000u * attempt;
            p.killWait = {true, now, 30000};
            p.escort.lost = {true, now, 15000};
            DungeonEventExecutor::HandFailure(p, Reason::NoTarget, now);
            Check(p.lastDriveMs == now && p.handedReason == Reason::NoTarget, "the hand-over is no lapse");
            p.stepReason = p.handedReason;
            p.handedReason = Reason::None;
            Out const out = DungeonEventExecutor::Advance(ev, p, R::Failed, now, 30000);
            Check(out == (attempt == 1 ? Out::Running : Out::Failed), "handed over: one retry, then the event fails");
            Check(p.failReason == Reason::NoTarget && p.stepIndex == 1, "the failure names its reason and its step");
            if (attempt == 1)
                Check(!p.killWait.started && !p.escort.lost.started, "the retry starts the waits anew");
        }
    }

    // A walk of a party-wide chain that never arrives: its bound, the retry, the end. A fight in between starts the
    // bound anew.
    {
        DungeonEvent const ev = Event(true, 0, 1, EventStepKind::MoveTo);
        DungeonEventProgress p = Started(0);
        DcChainState st;
        st.BeginStep(0);
        Out out = Out::Running;
        uint32 now = 0;
        bool fought = false;
        for (; out == Out::Running && now < 600000; now += 250)
        {
            if (now == 50000 && !fought)
            {
                fought = true;
                now += 40000;
            }
            if (DcPartyWideChain::CheckStepBound(st, DcEventStallRules::kWalkBoundMs, now, 6000) !=
                DcPartyWideChain::StepOutcome::Stalled)
                continue;
            st.stalled = true;
            p.stepStartMs = p.progressMs = now;  // Drive's rebase after a gap
            out = DungeonEventExecutor::Advance(
                ev, p, DcPartyWideChain::TakeStall(st, now) ? R::Blocked : R::Running, now, 30000);
        }
        Check(out == Out::Failed && now == 210250,
              "a walk that never arrives: two bounds after the fight, then the end");
    }

    std::cout << "dc-event-advance: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
