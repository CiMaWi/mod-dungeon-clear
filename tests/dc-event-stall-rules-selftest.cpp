/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the rule for a failing event step (src/Ai/Dungeon/DungeonClear/Util/DcEventStallRules.h,
// dungeons WD18): the first failure retries the same step, the second skips an optional event and fails a required
// one, progress past the retried step releases the retry, a rewind's replay of earlier steps keeps it, and no step
// gets a third attempt. Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcEventStallRules.h"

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
    using DcEventStallRules::Next;
    using DcEventStallRules::Retry;

    // The decision alone.
    Check(DcEventStallRules::Decide(false, true) == Next::Retry, "first failure, required: retry");
    Check(DcEventStallRules::Decide(false, false) == Next::Retry, "first failure, optional: retry");
    Check(DcEventStallRules::Decide(true, true) == Next::Fail, "second failure, required: fail");
    Check(DcEventStallRules::Decide(true, false) == Next::Skip, "second failure, optional: skip");

    // First failure retries the same step; the second ends the event by its kind.
    Retry required;
    Check(DcEventStallRules::OnFailed(required, 2, true) == Next::Retry, "required step 2 fails: retry");
    Check(required.step == 2, "the retry holds step 2");
    Check(DcEventStallRules::OnFailed(required, 2, true) == Next::Fail, "required step 2 fails again: fail");
    Check(required.step == -1, "a give-up releases the retry");
    Check(DcEventStallRules::OnFailed(required, 2, true) == Next::Retry, "the next activation has its own retry");

    Retry optional;
    Check(DcEventStallRules::OnFailed(optional, 0, false) == Next::Retry, "optional step 0 fails: retry");
    Check(DcEventStallRules::OnFailed(optional, 0, false) == Next::Skip, "optional step 0 fails again: skip");

    // Progress releases the retry: the retried step done, a later step's failure gets its own retry.
    Retry progress;
    DcEventStallRules::OnFailed(progress, 1, true);
    DcEventStallRules::OnDone(progress, 1);
    Check(progress.step == -1, "the retried step done: retry released");
    Check(DcEventStallRules::OnFailed(progress, 2, true) == Next::Retry, "a later step's failure: retry");

    // A rewind of the same event (a lapse between fights, a hook's restart) replays the earlier steps: they keep
    // the retry, and the replayed step's second failure ends the event.
    Retry lapse;
    DcEventStallRules::OnFailed(lapse, 2, true);
    DcEventStallRules::OnDone(lapse, 0);
    DcEventStallRules::OnDone(lapse, 1);
    Check(lapse.step == 2, "a rewind's replay of steps 0 and 1 keeps the retry");
    Check(DcEventStallRules::OnFailed(lapse, 2, true) == Next::Fail, "step 2 fails after the rewind: fail");

    // A failure at an earlier step during that replay is the second failure too.
    Retry earlier;
    DcEventStallRules::OnFailed(earlier, 3, false);
    DcEventStallRules::OnDone(earlier, 0);
    Check(DcEventStallRules::OnFailed(earlier, 1, false) == Next::Skip, "step 1 fails in the replay: skip");

    // The invariant: a step that keeps failing, with a rewind before every attempt, is tried twice and no more.
    Retry loop;
    int attempts = 0;
    for (int round = 0; round < 10; ++round)
    {
        DcEventStallRules::OnDone(loop, 0);  // the replay after a rewind
        ++attempts;
        if (DcEventStallRules::OnFailed(loop, 1, true) != Next::Retry)
            break;
    }
    Check(attempts == 2, "a failing step gets two attempts, never a third");

    // A new event, a new instance or a repeatable event's next pass starts from a cleared retry.
    Retry fresh = {};
    Check(fresh.step == -1, "a cleared retry holds no step");

    // A lost resource (WD23-iii): one rewind per activation, then the step fails, and the retry ends the event. The
    // invariant: however often the resource is lost, the hunt is rewound once and the losing step tried twice.
    uint8_t taken = 0;
    Check(DcEventStallRules::TakeLostRewind(taken), "the first loss rewinds");
    Check(!DcEventStallRules::TakeLostRewind(taken), "the second loss does not rewind");
    Check(!DcEventStallRules::TakeLostRewind(taken), "nor any later one");
    Retry lost;
    uint8_t lostTaken = 0;
    int rewinds = 0;
    int losses = 0;
    for (int round = 0; round < 10; ++round)
    {
        ++losses;
        if (DcEventStallRules::TakeLostRewind(lostTaken))
        {
            ++rewinds;
            continue;
        }
        if (DcEventStallRules::OnFailed(lost, 3, true) != Next::Retry)
            break;
    }
    Check(rewinds == 1 && losses == 3, "a resource lost every time: one rewind, two failures, then the end");

    // The reason a step names (dungeons WE14): one closed set of words, each its own, written in the failure lines
    // and as the `stuck event <reason>` row's last word.
    {
        using DcEventStallRules::Reason;
        struct Word
        {
            Reason reason;
            char const* word;
        };
        Word const words[] = {
            {Reason::None, "none"},
            {Reason::Timeout, "timeout"},
            {Reason::NoProgress, "no_progress"},
            {Reason::Blocked, "blocked"},
            {Reason::Failed, "failed"},
            {Reason::Dead, "dead"},
            {Reason::Casting, "casting"},
            {Reason::NoTarget, "no_target"},
            {Reason::BagsFull, "bags_full"},
            {Reason::CastRefused, "cast_refused"},
            {Reason::CastStarted, "cast_started"},
        };
        for (Word const& w : words)
            Check(std::strcmp(DcEventStallRules::ReasonWord(w.reason), w.word) == 0, std::string("word ") + w.word);
        bool distinct = true;
        for (Word const& a : words)
            for (Word const& b : words)
                if (&a != &b &&
                    std::strcmp(DcEventStallRules::ReasonWord(a.reason), DcEventStallRules::ReasonWord(b.reason)) == 0)
                    distinct = false;
        Check(distinct, "every reason has its own word");
        Check(std::strcmp(DcEventStallRules::ReasonWord(static_cast<Reason>(200)), "none") == 0,
              "an unknown reason reads none");

        // The failure's reason: the step's own when it named one, else how the step failed.
        using DcEventStallRules::Cause;
        Check(DcEventStallRules::FailReason(Reason::None, Cause::Timeout) == Reason::Timeout,
              "no reason of the step, timed out: timeout");
        Check(DcEventStallRules::FailReason(Reason::None, Cause::NoProgress) == Reason::NoProgress,
              "no reason of the step, the backstop: no_progress");
        Check(DcEventStallRules::FailReason(Reason::None, Cause::Blocked) == Reason::Blocked,
              "no reason of the step, blocked: blocked");
        Check(DcEventStallRules::FailReason(Reason::None, Cause::Failed) == Reason::Failed,
              "no reason of the step, failed: failed");
        Check(DcEventStallRules::FailReason(Reason::CastStarted, Cause::Timeout) == Reason::CastStarted,
              "the step's own reason wins over the timeout");
        Check(DcEventStallRules::FailReason(Reason::NoTarget, Cause::NoProgress) == Reason::NoTarget,
              "the step's own reason wins over the backstop");
        Check(std::strcmp(DcEventStallRules::CauseWord(Cause::Timeout), "timeout") == 0 &&
                  std::strcmp(DcEventStallRules::CauseWord(Cause::NoProgress), "no_progress") == 0 &&
                  std::strcmp(DcEventStallRules::CauseWord(Cause::Blocked), "blocked") == 0 &&
                  std::strcmp(DcEventStallRules::CauseWord(Cause::Failed), "failed") == 0,
              "the cause words are the reason words of a step that named none");
    }

    // A hook's item cast that started (dungeons WE14): its effect lands at the cast's end plus the script's delay, so
    // until kCastSettleMs after it a spent item is a cast that worked, not one to repeat (the second fire).
    {
        using DcEventStallRules::AwaitCastEffect;
        using DcEventStallRules::kCastSettleMs;
        Check(!AwaitCastEffect(false, 0), "no cast started: grant and cast");
        Check(AwaitCastEffect(true, 0), "the tick of the cast: wait");
        Check(AwaitCastEffect(true, 2100), "the first tick after a 2 s cast, the effect not yet in: wait");
        Check(AwaitCastEffect(true, kCastSettleMs - 1), "just inside the settle: wait");
        Check(!AwaitCastEffect(true, kCastSettleMs), "the settle passed: the cast missed, grant and cast again");
        Check(kCastSettleMs >= 2500 && kCastSettleMs <= 10000,
              "the settle covers a 2 s cast and a 0.5 s scripted delay, and leaves the 30 s step room to retry");
    }

    std::cout << "dc-event-stall-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
