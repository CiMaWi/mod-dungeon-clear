/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCLOOTCLOCKRULES_H
#define _PLAYERBOT_DCLOOTCLOCKRULES_H

#include <cstdint>

// THE LOOT CLOCK (dungeons-2 WE12). The loot wait (the owner's TryLootYield, the follower's follow-tank and
// hold-at-camp yields) lasts at most DC_LOOT_YIELD_TIMEOUT_MS per arm. Those calls do not run in combat, so a clock
// that is only reset when the wait ends kept the arm of the fight before and read 70 s or more at the first tick after
// it, "timing out" at once and on every tick. The rule: the clock arms at the first waiting tick; a fight (Fought, at
// the bot's own combat start) and a gap longer than kStaleMs since the call before (a branch that skipped the call) arm
// it anew; a tick that does not wait clears it; the timeout is reported once per arm, later ticks of the arm are
// Expired (advance, no new line/row).
//
// Game-free; pinned by tests/dc-loot-clock-rules-selftest.cpp.
namespace DcLootClockRules
{
// The longest gap between two calls of one wait. Calls come with the AI tick, up to 5 s apart in a bot without a fight
// (measured in a raid of 40: a bound of 2 s armed the clock anew again and again, and the raid stood at loot
// nobody finished until the run was stopped, PvE development WPE40b); a gap above this means another action took the
// ticks, so the old arm is stale. A fight may be shorter than this, so it clears the clock itself (Fought). The bound
// also limits the age a report can show: timeout + kStaleMs.
inline constexpr uint32_t kStaleMs = 10000;

struct Clock
{
    uint32_t startMs = 0;
    uint32_t lastTickMs = 0;
    bool armed = false;
    bool reported = false;
};

enum class Result
{
    Idle,      // not waiting (the clock is cleared)
    Waiting,   // waiting, inside the timeout
    TimedOut,  // the first tick at or past the timeout of this arm (log and row once)
    Expired    // a later tick of a timed-out arm (advance; no new log or row)
};

// The bot entered combat: the loot after the fight is a new wait, however short the fight was.
inline void Fought(Clock& clock) { clock = Clock(); }

inline uint32_t Age(Clock const& clock, uint32_t nowMs) { return clock.armed ? nowMs - clock.startMs : 0; }

// One call of the wait. `yielding` is the wait's own reading (loot flags).
inline Result Step(Clock& clock, uint32_t nowMs, bool yielding, uint32_t timeoutMs)
{
    if (!yielding)
    {
        clock = Clock();
        return Result::Idle;
    }
    if (clock.armed && nowMs - clock.lastTickMs > kStaleMs)
        clock = Clock();  // a skipped branch came between: this is a new wait
    if (!clock.armed)
    {
        clock.armed = true;
        clock.startMs = nowMs;
        clock.reported = false;
    }
    clock.lastTickMs = nowMs;
    if (nowMs - clock.startMs < timeoutMs)
        return Result::Waiting;
    if (clock.reported)
        return Result::Expired;
    clock.reported = true;
    return Result::TimedOut;
}
}  // namespace DcLootClockRules

#endif
