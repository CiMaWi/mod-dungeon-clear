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

    // A hook that sends the party round again while it sees something left at one of its places (dungeons WJ10):
    // kSweepRewinds rounds, counted anew when fewer places are held than ever before in this activation (`fewest`,
    // 0 = no round yet). The number of places only falls so far, so the rounds end.
    constexpr uint8_t kSweepRewinds = 5;

    inline bool TakeSweepRewind(uint8_t& taken, uint8_t& fewest, uint8_t held)
    {
        if (fewest == 0 || held < fewest)
        {
            fewest = held;
            taken = 0;
        }
        return TakeLostRewind(taken, kSweepRewinds);
    }

    // Why a step is still running, or why it failed (dungeons WE14). A step that works through a hook (a Custom step)
    // names what it is waiting on each tick; the executor keeps the last one of the attempt, writes it in its log
    // lines and, for a step that failed after its retry, as the last word of the `stuck event <reason>` row
    // (world-log.md). A step that names none fails with how it failed (the first four after None).
    enum class Reason : uint8_t
    {
        None,         // no reason named: a step that gives none, an old row
        Timeout,      // the step ran its whole timeout
        NoProgress,   // the event's forward-progress backstop: its furthest step did not move
        Blocked,      // the step reported it cannot be done unaided
        Failed,       // the step reported a failure
        Dead,         // the bot that drives the step is dead
        Casting,      // another cast of the bot is in flight; the step waits for it
        NoTarget,     // the object the step works on is not within reach of the bot
        BagsFull,     // the item the step needs could not be put in the bags
        CastRefused,  // the step's cast did not start (the log line names the cast's result)
        CastStarted,  // the step's cast started; the step waits for its effect
    };

    inline char const* ReasonWord(Reason reason)
    {
        switch (reason)
        {
            case Reason::Timeout:
                return "timeout";
            case Reason::NoProgress:
                return "no_progress";
            case Reason::Blocked:
                return "blocked";
            case Reason::Failed:
                return "failed";
            case Reason::Dead:
                return "dead";
            case Reason::Casting:
                return "casting";
            case Reason::NoTarget:
                return "no_target";
            case Reason::BagsFull:
                return "bags_full";
            case Reason::CastRefused:
                return "cast_refused";
            case Reason::CastStarted:
                return "cast_started";
            default:
                return "none";
        }
    }

    // How a step failed (DungeonEventExecutor::Advance): its timeout ran out, the backstop tripped, or the step
    // reported Blocked or Failed.
    enum class Cause : uint8_t
    {
        Timeout,
        NoProgress,
        Blocked,
        Failed,
    };

    // The failure's reason: the step's own, named in the failing attempt, else how it failed.
    inline Reason FailReason(Reason stepReason, Cause cause)
    {
        if (stepReason != Reason::None)
            return stepReason;
        switch (cause)
        {
            case Cause::Timeout:
                return Reason::Timeout;
            case Cause::NoProgress:
                return Reason::NoProgress;
            case Cause::Blocked:
                return Reason::Blocked;
            default:
                return Reason::Failed;
        }
    }

    inline char const* CauseWord(Cause cause) { return ReasonWord(FailReason(Reason::None, cause)); }

    // A hook's item cast that started (dungeons WE14): the item is spent at the cast's end and its effect (a scripted
    // object's answer) comes a moment later, so for kCastSettleMs after the cast's start a spent item means the cast
    // worked: the hook waits (reason cast_started) instead of granting and casting again. Past it the cast missed and
    // the hook grants and casts once more, well inside the step's timeout.
    constexpr uint32_t kCastSettleMs = 5000;

    inline bool AwaitCastEffect(bool castStarted, uint32_t sinceCastMs)
    {
        return castStarted && sinceCastMs < kCastSettleMs;
    }

    // The sweep that latches a conditional event whose completion only its own condition shows
    // (DungeonEventExecutor::SweepCompletedConditionalEvents, dungeons WJ19). A condition is false both when the work
    // is done and when the leader has walked out of its reach, so an event may say whether it can be judged from here
    // (DungeonEvent::canJudge; one that names nothing always can). Where it cannot, the sweep leaves what it
    // remembers, and a later look from near enough latches it or finds it due again.
    enum class Sweep : uint8_t
    {
        Leave,     // nothing to note
        Remember,  // due: a later not-due from within reach reads as done
        Done,      // was due, is not, and this is a place to see that from: latch it
    };

    inline Sweep OnSweep(bool due, bool seenDue, bool canJudge)
    {
        if (due)
            return Sweep::Remember;
        return seenDue && canJudge ? Sweep::Done : Sweep::Leave;
    }

    // A door's event (dungeons-5 DN21): condition and judge look at the same thing, the door. Due while it is found
    // shut and its turn has come; judged wherever it is found. So only a door found open latches the event: a
    // condition that also asks for something farther off reads false from inside the judge's circle, as if done.
    inline bool DoorDue(bool isTurn, bool found, bool shut)
    {
        return isTurn && found && shut;
    }

    inline bool DoorJudged(bool isTurn, bool found)
    {
        return isTurn && found;
    }

    // The waits a drive path holds before the executor sees the step (dungeons WJ10). Each has a clock here, and when
    // it is over the path hands the executor a failure (DungeonEventExecutor::HandFailure): the retry and the end stay
    // the executor's. A clock adds up the time between two readings; a longer gap than `gapMs` (a fight, another
    // action's work) adds nothing, so a wait is never charged for time in which nobody waited.
    struct WaitClock
    {
        bool started = false;
        uint32_t lastMs = 0;
        uint32_t waitedMs = 0;
    };

    // `counts` false: the time since the last reading is not charged either.
    inline void Tick(WaitClock& clock, uint32_t now, uint32_t gapMs, bool counts)
    {
        uint32_t const passed = clock.started ? now - clock.lastMs : 0;
        if (counts && passed <= gapMs)
            clock.waitedMs += passed;
        clock.started = true;
        clock.lastMs = now;
    }

    // The bound of a step without its own timeout: a walk of the party-wide chain.
    constexpr uint32_t kWalkBoundMs = 60000;

    // A kill step's creature lives and no route reaches it: the tick is given back until the step's timeout is over. A
    // fight stops the clock; the caller clears it when a creature can be reached.
    inline bool KillWaitOver(WaitClock& clock, uint32_t now, uint32_t gapMs, uint32_t timeoutMs, bool fighting)
    {
        Tick(clock, now, gapMs, !fighting);
        return timeoutMs > 0 && clock.waitedMs >= timeoutMs;
    }

    // The escort step: no timeout of its own, two clocks instead.
    // Lost: the leader does not keep up with the escorted creature (or does not see it) and gets no nearer to it.
    constexpr uint32_t kEscortLostMs = 15000;
    // Still: the creature stands in its place and nobody fights. Its longest scripted pause without a fight is 32.5 s.
    constexpr uint32_t kEscortStillMs = 5 * 60 * 1000;
    // A step this long is a move of the creature, or the leader got nearer to it.
    constexpr float kEscortMoveYd = 1.0f;

    // The leader arrived at a place it walks to by itself.
    constexpr float kEscortArriveYd = 10.0f;
    // A respawn due within this is waited for at the creature's first place: the core brings a killed one back after
    // its spawn time and its corpse's (5 min each for an elite). One held for longer is not waited for.
    constexpr int64_t kEscortRespawnWaitS = 11 * 60;

    // The creature is out of sight (dungeons WJ17): where the leader goes.
    enum class EscortWalk : uint8_t
    {
        None,        // it stays: the creature was never seen, or it was lost a second time
        ToCreature,  // alive on the map
        ToStart      // gone: back to the first place, where the escort begins again
    };

    struct EscortRecall
    {
        bool goingBack = false;
        bool wentBack = false;  // once per run
    };

    // One reading per tick for a creature known from before and not in sight.
    inline EscortWalk OnEscortUnseen(EscortRecall& recall, bool alive)
    {
        if (alive)
        {
            recall.goingBack = false;
            return EscortWalk::ToCreature;
        }
        if (!recall.goingBack)
        {
            if (recall.wentBack)
                return EscortWalk::None;
            recall.goingBack = true;
            recall.wentBack = true;
        }
        return EscortWalk::ToStart;
    }

    // The leader stands at the first place and the dead creature is due back: the wait is nobody's failure.
    inline bool EscortAwaited(float distanceToStart, int64_t respawnInS)
    {
        return distanceToStart <= kEscortArriveYd && respawnInS <= kEscortRespawnWaitS;
    }

    struct EscortClock
    {
        WaitClock lost;
        WaitClock still;
        bool placed = false;  // x, y, z: where the creature last came to stand
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float nearest = -1.0f;  // the leader's nearest distance while it does not keep up; -1: none yet
        EscortWalk walk = EscortWalk::None;  // what that distance is measured to
    };

    struct EscortSight
    {
        bool keepingUp = false;
        bool fighting = false;
        bool seen = false;  // the creature or the place walked to is known; the place and the distance hold
        bool awaited = false;  // EscortAwaited: nothing is charged
        EscortWalk walk = EscortWalk::None;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float distance = 0.0f;
    };

    // One reading per tick of the escort. None: it goes on.
    inline Reason OnEscort(EscortClock& clock, EscortSight const& sight, uint32_t now, uint32_t gapMs)
    {
        // After a fight or a gap the creature may have gone on: the distances are compared anew.
        bool const held = sight.fighting || sight.awaited;
        if (held || sight.walk != clock.walk || (clock.lost.started && now - clock.lost.lastMs > gapMs))
            clock.nearest = -1.0f;
        clock.walk = sight.walk;
        Tick(clock.lost, now, gapMs, !held);
        Tick(clock.still, now, gapMs, !held);

        if (sight.keepingUp)
        {
            clock.lost.waitedMs = 0;
            clock.nearest = -1.0f;
        }
        else if (sight.seen && !held &&
                 (clock.nearest < 0.0f || sight.distance <= clock.nearest - kEscortMoveYd))
        {
            // The first distance starts the comparison; only a nearer one is progress.
            if (clock.nearest >= 0.0f)
                clock.lost.waitedMs = 0;
            clock.nearest = sight.distance;
        }

        if (sight.seen)
        {
            float const dx = sight.x - clock.x;
            float const dy = sight.y - clock.y;
            float const dz = sight.z - clock.z;
            if (!clock.placed || dx * dx + dy * dy + dz * dz >= kEscortMoveYd * kEscortMoveYd)
            {
                clock.placed = true;
                clock.x = sight.x;
                clock.y = sight.y;
                clock.z = sight.z;
                clock.still.waitedMs = 0;
            }
        }
        if (held)
            clock.still.waitedMs = 0;

        if (clock.lost.waitedMs >= kEscortLostMs)
            return Reason::NoTarget;
        return clock.still.waitedMs >= kEscortStillMs ? Reason::NoProgress : Reason::None;
    }
}  // namespace DcEventStallRules

#endif
