/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWIPERULES_H
#define _PLAYERBOT_DCWIPERULES_H

#include <cstdint>

// The game-free half of a wipe in a 5-man run (dungeons WD3b, PLAN §3.7): the whole party is dead, its members
// release, run back as ghosts, rise at the entrance and try the place once more; a second wipe at the same place ends
// the run wiped out. The writers (Action/DcWipeActions.cpp) gather the facts; the decisions are here, pinned by
// tests/dc-wipe-rules-selftest.cpp. A place ("point") is the count of the run's bosses down when the party died: no
// checkpoints exist, so the trash before the next boss is one place.
namespace DcWipeRules
{
    // How long a wiped party has to be back inside, alive, counted from the wipe: the ghost's walk from the
    // graveyard to the entrance plus the wait for the slowest member. Past it the ghost takes the spirit healer and
    // the run ends. A safety bound, never a pace.
    inline constexpr uint32_t kRecoveryMs = 10u * 60u * 1000u;

    // A refused zone-line report is repeated this often (the walk-out's own resend).
    inline constexpr uint32_t kTriggerResendMs = 3000u;

    // What a wipe does to the run.
    enum class Next : uint8_t
    {
        Recover,  // release, run back, rise, try the place again
        End,      // the second wipe at the same place: the run ends wiped out, the members leave after they rise
    };

    // The run's wipes: the place of the last one and how many happened there.
    struct Count
    {
        uint32_t point = 0;
        uint32_t wipes = 0;
    };

    // A wipe at `point` (bosses down): the first at a place recovers, the second at the same place ends the run; a
    // boss killed since the last wipe makes a new place, which recovers once more.
    inline Next OnWipe(Count& count, uint32_t point)
    {
        if (count.wipes == 0 || count.point != point)
        {
            count.point = point;
            count.wipes = 1;
            return Next::Recover;
        }
        ++count.wipes;
        return Next::End;
    }

    // getMSTime() stamps: `budgetMs` passed since `sinceMs` (the difference wraps like getMSTimeDiff). A stamp of 0 is
    // "not started" and never overdue.
    inline bool Overdue(uint32_t sinceMs, uint32_t nowMs, uint32_t budgetMs)
    {
        return sinceMs != 0 && nowMs - sinceMs >= budgetMs;
    }

    // The run owner's hold after a wipe, one step per tick once it stands inside again alive.
    enum class Hold : uint8_t
    {
        Wait,   // members still outside or dead, or the retry wait runs: the run stays paused
        Retry,  // all are back and the wait passed: the run goes on to the place (the `retry` row)
        End,    // the recovery's deadline passed with members missing: the run ends wiped out
    };

    // `allBack`: every member stands alive in the run's instance. `allBackSinceMs`: when that was first seen (0: not
    // yet). `wipeMs`: the wipe's stamp. The wait counts from the moment all are back, so the last riser rests too.
    inline Hold HoldStep(bool allBack, uint32_t allBackSinceMs, uint32_t wipeMs, uint32_t nowMs, uint32_t waitMs,
                         uint32_t recoveryMs = kRecoveryMs)
    {
        if (allBack)
            return allBackSinceMs != 0 && Overdue(allBackSinceMs, nowMs, waitMs) ? Hold::Retry : Hold::Wait;
        return Overdue(wipeMs, nowMs, recoveryMs) ? Hold::End : Hold::Wait;
    }

    // The retry row's word (index = the place, value 0).
    inline char const* RetryWord() { return "retry"; }
}

// A member's way back after a wipe, on the member's own run state (its own thread: a ghost walks on the continent's
// map while the run's owner is elsewhere). Set by the first body that sees the wipe, for every member on its map.
struct DcWipeRecovery
{
    bool active = false;
    bool leaveAfter = false;   // the run ended at this wipe: once risen inside, the member leaves (WD3a's way out)
    uint32_t map = 0;          // the run's map: the ghost walks to the zone line that leads there
    uint32_t instanceId = 0;   // the run's instance
    uint32_t sinceMs = 0;      // getMSTime() of the wipe (never 0)
    uint32_t triggerId = 0;    // the entrance zone line the ghost walks to (0: not chosen yet)
    uint32_t triggerSentMs = 0;
};

// The run owner's hold after a recovering wipe (the run stays enabled and paused until the retry).
struct DcWipeHold
{
    bool active = false;
    uint32_t point = 0;           // the place the party wiped at (the `retry` row's index)
    uint32_t sinceMs = 0;         // getMSTime() of the wipe (never 0)
    uint32_t allBackSinceMs = 0;  // getMSTime() when all members first stood alive inside (0: not yet)
};

#endif
