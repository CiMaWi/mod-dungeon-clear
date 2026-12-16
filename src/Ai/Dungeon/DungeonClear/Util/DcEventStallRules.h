/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCEVENTSTALLRULES_H
#define _PLAYERBOT_DCEVENTSTALLRULES_H

#include <cstdint>

// The game-free rule for an event step that fails (dungeons WD18): a step that times out, reports Failed or Blocked,
// or trips the no-progress backstop (DungeonEventExecutor::Advance) gets one retry of the same step with fresh clocks.
// A second failure before the retried step is passed ends the event: an optional event lets the clear move on, a
// required one ends the run failed (both with one `stuck event` row, written by the drive paths). Nothing waits for a
// human: in a party of bots nobody answers. Pinned by tests/dc-event-stall-rules-selftest.cpp.
namespace DcEventStallRules
{
    enum class Next : uint8_t
    {
        Retry,  // run the same step again, its clocks re-stamped
        Skip,   // an optional event: give it up, the clear moves on
        Fail,   // a required event: the run ends failed
    };

    // The retry an event holds: the index of the step retried, -1 for none. Kept on DungeonEventProgress, cleared
    // for a new event, a new instance and a repeatable event's next pass, and NOT by a rewind of the same event (a
    // lapse or a hook's restart): a rewound event replays its earlier steps, and clearing on that replay would give a
    // step that fails between fights a retry each time, for ever.
    struct Retry
    {
        int32_t step = -1;
    };

    // The decision without its bookkeeping: the first failure retries, the second skips or fails by `required`.
    inline Next Decide(bool retried, bool required)
    {
        if (!retried)
            return Next::Retry;
        return required ? Next::Fail : Next::Skip;
    }

    // A step failed at `step`. Any failure while a retry is held is the second, also one at an earlier step of a
    // rewound replay. A give-up releases the retry, so the next activation of the event starts with its own.
    inline Next OnFailed(Retry& retry, uint32_t step, bool required)
    {
        Next const next = Decide(retry.step >= 0, required);
        retry.step = next == Next::Retry ? static_cast<int32_t>(step) : -1;
        return next;
    }

    // A step reported done at `step`: the retried step or one past it done is progress and releases the retry; an
    // earlier step done again (the replay after a rewind) keeps it.
    inline void OnDone(Retry& retry, uint32_t step)
    {
        if (retry.step >= 0 && step >= static_cast<uint32_t>(retry.step))
            retry.step = -1;
    }

    // A hook's rewind for a resource the event lost on the way (dungeons WD23-iii: BRD's Lyceum torches lapsed on a
    // brazier walk that the room's fights kept restarting, and the hook sent the party back to the hunt, again and
    // again): kLostRewinds per event activation. Past it the loss is the step's failure, which the one retry above then
    // ends; a step never loops. `taken` is kept across the rewinds and cleared with the retry.
    constexpr uint8_t kLostRewinds = 1;

    inline bool TakeLostRewind(uint8_t& taken, uint8_t bound = kLostRewinds)
    {
        if (taken >= bound)
            return false;
        ++taken;
        return true;
    }
}  // namespace DcEventStallRules

#endif
