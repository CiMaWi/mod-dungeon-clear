/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the rule for a failing event step (src/Ai/Dungeon/DungeonClear/Util/DcEventStallRules.h,
// dungeons WD18): the first failure retries the same step, the second skips an optional event and fails a required
// one, progress past the retried step releases the retry, a rewind's replay of earlier steps keeps it, and no step
// gets a third attempt. Also the waits held outside the executor (dungeons WJ10): over generated orders of sights,
// losses and fights each ends within its bound, and an escort that walks, fights or pauses never does. Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json). Also the pairs of a conditional event's
// condition and judge (dungeons-5 DN21), read from the event sources against the table below.
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <regex>
#include <set>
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

// Every event with a judge of its own, and the one thing both its condition and its judge look at.
struct Pair
{
    char const* file;
    char const* condition;
    char const* judge;
    char const* looksAt;
};

Pair const kPairs[] = {
    {"Uldaman", "UldamanIronayaSeal", "UldamanIronayaJudged", "the seal door, 120 yd"},
    {"DireMaul", "GordokCourtyardDoor", "GordokCourtyardDoorFound", "the door, 25 yd"},
    {"DireMaul", "GordokInnerDoor", "GordokInnerDoorFound", "the door, 25 yd"},
    {"DireMaul", "CrescentDoorLower", "CrescentDoorLowerFound", "the door, 25 yd"},
    {"DireMaul", "CrescentDoorUpper", "CrescentDoorUpperFound", "the door, 25 yd"},
    {"ShadowfangKeep", "SfkSorcererGate", "SfkSorcererGateFound", "the gate, 60 yd; the boss map-wide"},
    {"Stratholme", "StrTimmyGated", "StrTimmyCorner", "the corner: the condition asks the judge first"},
    {"Arcatraz", "ArcEredarRoom", "ArcEredarRoomNear", "the room: judged 60 yd, its spawns within 14, searched 80"},
};

std::string EventSource(std::string const& name)
{
    std::string const self = __FILE__;
    std::string const root = self.substr(0, self.find_last_of("/\\") + 1) + "../";
    std::ifstream file(root + "src/Ai/Dungeon/DungeonClear/Data/Events/" + name + "Events.cpp");
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

void CheckPairs()
{
    std::regex const wired(R"(\.Conditional\(&(\w+)\)\s*\.JudgedFrom\(&(\w+)\))");
    std::regex const judged(R"(\.JudgedFrom\()");
    std::set<std::string> files;
    for (Pair const& pair : kPairs)
        files.insert(pair.file);

    size_t found = 0;
    for (std::string const& name : files)
    {
        std::string const source = EventSource(name);
        Check(!source.empty(), name + ": the event source is read");
        size_t pairs = 0;
        for (std::sregex_iterator it(source.begin(), source.end(), wired), end; it != end; ++it, ++pairs)
        {
            bool listed = false;
            for (Pair const& pair : kPairs)
                listed = listed || (name == pair.file && (*it)[1] == pair.condition && (*it)[2] == pair.judge);
            Check(listed, name + ": " + (*it)[1].str() + " / " + (*it)[2].str() + " is in the table");
        }
        size_t const judges = std::distance(std::sregex_iterator(source.begin(), source.end(), judged),
                                            std::sregex_iterator());
        Check(judges == pairs, name + ": every judge is wired beside its condition");
        found += pairs;
    }
    Check(found == std::size(kPairs), "every pair of the table is wired");

    // The door's condition looks at the door alone: no search for what stands behind it.
    std::string const source = EventSource("Uldaman");
    size_t const begin = source.find("bool UldamanIronayaSeal(Player* bot, AiObjectContext* context)\n    {");
    size_t const end = source.find("\n    }\n", begin);
    Check(begin != std::string::npos && end != std::string::npos, "the door's condition is found");
    if (begin == std::string::npos || end == std::string::npos)
        return;
    std::string const body = source.substr(begin, end - begin);
    Check(body.find("FindNearestCreature") == std::string::npos, "the door's condition asks for no creature");
    Check(body.find("DoorDue(") != std::string::npos, "the door's condition is the rule's");
    Check(source.find("DoorJudged(") != std::string::npos, "the door's judge is the rule's");
}
}  // namespace

int main()
{
    using DcEventStallRules::Next;
    using DcEventStallRules::Retry;

    // The sweep's latch (dungeons WJ19): {due, can be judged from here} per look, the step expected. What was seen
    // due is kept across the looks, as the context value keeps it across a wipe.
    {
        using DcEventStallRules::Sweep;
        struct Look
        {
            bool due;
            bool canJudge;
            Sweep expected;
            char const* what;
        };
        Look const looks[] = {
            {false, true, Sweep::Leave, "never due: not done"},
            {false, false, Sweep::Leave, "never due, far: not done"},
            {true, true, Sweep::Remember, "due"},
            {false, false, Sweep::Leave, "due, then far: not done"},
            {false, false, Sweep::Leave, "still far: not done"},
            {true, true, Sweep::Remember, "back and still due: due again"},
            {false, false, Sweep::Leave, "a wipe, the leader at the entrance: not done"},
            {false, false, Sweep::Leave, "on the way back: not done"},
            {true, true, Sweep::Remember, "after the wipe: due again"},
            {false, true, Sweep::Done, "due, near and cleared: done"},
        };
        bool seenDue = false;
        for (Look const& look : looks)
        {
            Sweep const step = DcEventStallRules::OnSweep(look.due, seenDue, look.canJudge);
            Check(step == look.expected, look.what);
            seenDue = seenDue || step == Sweep::Remember;
        }
    }

    CheckPairs();

    // A door's event (dungeons-5 DN21). The party sees the door due, falls back to where the door is in reach and
    // the creature behind it is not, comes back, and the door opens. {door found, door shut, creature in reach}.
    {
        using DcEventStallRules::Sweep;
        struct Look
        {
            bool found;
            bool shut;
            bool creature;
            Sweep expected;
            Sweep mutant;  // due asks for the creature too
            char const* what;
        };
        Look const looks[] = {
            {false, false, false, Sweep::Leave, Sweep::Leave, "the door not yet found"},
            {true, true, true, Sweep::Remember, Sweep::Remember, "the door found shut: due"},
            {true, true, false, Sweep::Remember, Sweep::Done, "fallen back, the door still in reach: due"},
            {false, false, false, Sweep::Leave, Sweep::Leave, "out of the door's reach: not done"},
            {true, true, true, Sweep::Remember, Sweep::Remember, "back: due"},
            {true, false, true, Sweep::Done, Sweep::Done, "the door found open: done"},
        };
        bool seenDue = false;
        bool mutantSeenDue = false;
        for (Look const& look : looks)
        {
            bool const judged = DcEventStallRules::DoorJudged(true, look.found);
            bool const due = DcEventStallRules::DoorDue(true, look.found, look.shut);
            Sweep const step = DcEventStallRules::OnSweep(due, seenDue, judged);
            Check(step == look.expected, look.what);
            seenDue = seenDue || step == Sweep::Remember;
            Sweep const mutant = DcEventStallRules::OnSweep(due && look.creature, mutantSeenDue, judged);
            Check(mutant == look.mutant, std::string("mutant: ") + look.what);
            mutantSeenDue = mutantSeenDue || mutant == Sweep::Remember;
        }
        Check(!DcEventStallRules::DoorDue(false, true, true), "not the door's turn: not due");
        Check(!DcEventStallRules::DoorJudged(false, true), "not the door's turn: not judged");
    }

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

    // A wait outside the executor hands over a failure when its clock is over; the retry starts a new clock. So a wait
    // that nothing ends has two bounds, and its time in fights and gaps is not charged.
    constexpr uint32_t gap = 6000;
    std::mt19937 rng(20261226);
    auto const pick = [&rng](uint32_t lo, uint32_t hi)
    { return lo + static_cast<uint32_t>(rng() % (hi - lo + 1)); };

    // A kill step whose creature has no route, with fights and gaps in any order between the ticks.
    {
        bool bounded = true;
        bool exact = true;
        for (int order = 0; order < 500; ++order)
        {
            uint32_t const timeout = pick(5, 120) * 1000;
            DcEventStallRules::WaitClock clock;
            Retry retry;
            uint32_t now = pick(0, 1) ? 0xFFFFF000u : pick(1, 100000);  // also across the clock's wrap
            uint32_t waited = 0;  // the time this attempt really waited
            int attempts = 0;
            bool ended = false;
            bool first = true;
            for (int tick = 0; tick < 200000 && !ended; ++tick)
            {
                uint32_t const kind = pick(0, 9);
                uint32_t const step = kind == 0 ? pick(gap + 1, 90000) : pick(100, 3000);
                bool const fighting = kind == 1;
                now += step;
                if (!first && !fighting && step <= gap)
                    waited += step;
                first = false;
                bool const over = DcEventStallRules::KillWaitOver(clock, now, gap, timeout, fighting);
                if (over != (waited >= timeout))
                    exact = false;
                if (!over)
                    continue;
                ++attempts;
                ended = DcEventStallRules::OnFailed(retry, 2, true) == Next::Fail;
                clock = {};
                waited = 0;
                first = true;
            }
            bounded = bounded && ended && attempts == 2;
        }
        Check(bounded, "a kill step without a route: one retry, then the end, in every order");
        Check(exact, "its clock charges the waiting alone: no fight and no gap");
        DcEventStallRules::WaitClock off;
        bool over = false;
        for (uint32_t now = 0; now < 3600000; now += 1000)
            over = over || DcEventStallRules::KillWaitOver(off, now, gap, 0, false);
        Check(!over, "a timeout of 0 is no bound, as in the executor");
    }

    // The escort.
    {
        using DcEventStallRules::EscortClock;
        using DcEventStallRules::EscortSight;
        using DcEventStallRules::Reason;

        auto const sightAt = [](float x, bool keepingUp, bool fighting, float distance)
        {
            EscortSight s;
            s.seen = true;
            s.x = x;
            s.keepingUp = keepingUp;
            s.fighting = fighting;
            s.distance = distance;
            return s;
        };

        // Healthy orders: walks, fights, and pauses of up to 32.5 s, the leader beside the creature, behind it and
        // catching up, or out of sight for less than the bound.
        bool healthy = true;
        for (int order = 0; order < 300; ++order)
        {
            EscortClock clock;
            uint32_t now = pick(1, 100000);
            float x = 0.0f;
            for (int leg = 0; leg < 60; ++leg)
            {
                uint32_t const kind = pick(0, 4);
                uint32_t const length = kind == 1 ? 32500 : kind == 3 ? 14000 : pick(1, 120) * 1000;
                float distance = 80.0f;
                for (uint32_t t = 0; t < length;)
                {
                    uint32_t const step = pick(100, 1500);
                    t += step;
                    now += step;
                    EscortSight s;
                    if (kind == 0)  // it walks, 2.5 yd/s
                        s = sightAt(x += 0.0025f * static_cast<float>(step), true, false, 5.0f);
                    else if (kind == 1)  // the scripted pause
                        s = sightAt(x, true, false, 5.0f);
                    else if (kind == 2)  // a fight, the creature near or lost
                        s = sightAt(x, pick(0, 1) != 0, true, 40.0f);
                    else if (kind == 4 && distance > 5.0f)  // the leader catches up, 1 yd/s net
                    {
                        distance -= 0.001f * static_cast<float>(step);
                        s = sightAt(x += 0.0025f * static_cast<float>(step), false, false, distance);
                    }
                    else if (kind == 4)
                        s = sightAt(x += 0.0025f * static_cast<float>(step), true, false, 5.0f);
                    // kind 3: not seen, for less than the bound; the default sight
                    if (t > length && kind == 3)
                        s = sightAt(x, true, false, 5.0f);
                    if (DcEventStallRules::OnEscort(clock, s, now, gap) != Reason::None)
                        healthy = false;
                }
                now += 1000;
                x += 2.0f;
                if (DcEventStallRules::OnEscort(clock, sightAt(x, true, false, 5.0f), now, gap) != Reason::None)
                    healthy = false;
            }
        }
        Check(healthy, "an escort that walks, fights, pauses 32.5 s or is caught up with is never ended");

        // A creature that is gone, or runs from the leader: no_target after 15 s, twice, then the end.
        for (bool const seen : {false, true})
        {
            EscortClock clock;
            Retry retry;
            uint32_t now = 1000;
            uint32_t const start = now;
            int ends = 0;
            float away = 30.0f;
            for (; ends < 2 && now < 600000; now += 250)
            {
                away += 0.5f;
                EscortSight const s = seen ? sightAt(away, false, false, away) : EscortSight{};
                Reason const r = DcEventStallRules::OnEscort(clock, s, now, gap);
                if (r == Reason::None)
                    continue;
                ++ends;
                Check(r == Reason::NoTarget, "a lost escort fails with no_target");
                Check(DcEventStallRules::OnFailed(retry, 1, true) == (ends == 1 ? Next::Retry : Next::Fail),
                      "a lost escort: one retry, then the end");
                clock = {};
            }
            Check(ends == 2 && now - start <= 2 * DcEventStallRules::kEscortLostMs + 1000,
                  "a lost escort ends within two bounds");
        }

        // The night's case: the leader beside a creature that stands. no_progress after 5 min, twice, then the end.
        {
            EscortClock clock;
            uint32_t now = 1000;
            Reason r = Reason::None;
            for (; r == Reason::None && now < 3600000; now += 250)
                r = DcEventStallRules::OnEscort(clock, sightAt(7.0f, true, false, 5.0f), now, gap);
            Check(r == Reason::NoProgress && now - 1250 == DcEventStallRules::kEscortStillMs,
                  "an escort that stands for 5 min without a fight fails with no_progress");
        }

        // Out of sight (dungeons WJ17).
        {
            using DcEventStallRules::EscortRecall;
            using DcEventStallRules::EscortWalk;
            using DcEventStallRules::OnEscortUnseen;
            EscortRecall recall;
            Check(OnEscortUnseen(recall, true) == EscortWalk::ToCreature && !recall.wentBack, "alive: go to it");
            Check(OnEscortUnseen(recall, false) == EscortWalk::ToStart, "gone: back to the first place");
            Check(OnEscortUnseen(recall, false) == EscortWalk::ToStart, "the walk back goes on");
            Check(OnEscortUnseen(recall, true) == EscortWalk::ToCreature, "it is back: go to it");
            Check(OnEscortUnseen(recall, false) == EscortWalk::None, "gone again: once per run");

            using DcEventStallRules::EscortAwaited;
            Check(EscortAwaited(5.0f, 600) && EscortAwaited(5.0f, -10), "there, the respawn due: waited for");
            Check(!EscortAwaited(50.0f, 300) && !EscortAwaited(5.0f, 7200), "still walking, or a day away: not");

            // The walk back gets nearer, then the party waits 5 min at the place: never ended. A second target that
            // is farther than the last is compared anew.
            EscortClock clock;
            uint32_t now = 1000;
            EscortSight s = sightAt(3.0f, false, false, 6.0f);
            DcEventStallRules::OnEscort(clock, s, now, gap);
            s.walk = EscortWalk::ToStart;
            bool ok = true;
            for (float away = 150.0f; away > 5.0f; away -= 1.75f)
            {
                s.distance = away;
                ok = ok && DcEventStallRules::OnEscort(clock, s, now += 250, gap) == Reason::None;
            }
            s.awaited = true;
            for (int tick = 0; tick < 1300; ++tick)
                ok = ok && DcEventStallRules::OnEscort(clock, s, now += 250, gap) == Reason::None;
            Check(ok, "a walk back and a 5 min wait for the respawn end nothing");
            s.awaited = false;
            Reason r = Reason::None;
            uint32_t const from = now;
            while (r == Reason::None && now < from + 60000)
                r = DcEventStallRules::OnEscort(clock, s, now += 250, gap);
            Check(r == Reason::NoTarget && now - from <= DcEventStallRules::kEscortLostMs + 500,
                  "no respawn due: lost after 15 s");
        }

        // Any order at all: while nobody fights, the creature stays in its place and the leader gets no nearer, the
        // escort ends within the longer bound of waited time.
        bool ends = true;
        for (int order = 0; order < 300; ++order)
        {
            EscortClock clock;
            uint32_t now = pick(1, 100000);
            uint32_t waited = 0;
            Reason r = Reason::None;
            for (int tick = 0; tick < 100000 && r == Reason::None; ++tick)
            {
                bool const lapse = pick(0, 19) == 0;
                uint32_t const step = lapse ? pick(gap + 1, 600000) : pick(100, 3000);
                now += step;
                waited += lapse ? 0 : step;
                // The first tick sees the creature: its place is known from the start.
                EscortSight const s = tick > 0 && pick(0, 3) == 0
                                          ? EscortSight{}
                                          : sightAt(3.0f, pick(0, 1) != 0, false, 20.0f);
                r = DcEventStallRules::OnEscort(clock, s, now, gap);
            }
            ends = ends && r != Reason::None && waited <= DcEventStallRules::kEscortStillMs + 6000;
        }
        Check(ends, "an escort without progress ends within its bound in every order");
    }

    // The sweep: rounds over places that are held. Every order of holds ends, and fewer held places give new rounds.
    {
        using DcEventStallRules::TakeSweepRewind;
        uint8_t rounds = 0;
        uint8_t fewest = 0;
        int same = 0;
        while (TakeSweepRewind(rounds, fewest, 3))
            ++same;
        Check(same == DcEventStallRules::kSweepRewinds, "the same places held: five rounds, then the failure");
        Check(TakeSweepRewind(rounds, fewest, 2) && rounds == 1, "fewer places held: counted anew");
        Check(TakeSweepRewind(rounds, fewest, 3) && rounds == 2, "more held again: not counted anew");
        bool bounded = true;
        for (int order = 0; order < 2000; ++order)
        {
            uint8_t taken = 0;
            uint8_t least = 0;
            Retry retry;
            int turns = 0;
            for (; turns < 1000; ++turns)
                if (!TakeSweepRewind(taken, least, static_cast<uint8_t>(pick(1, 7))) &&
                    DcEventStallRules::OnFailed(retry, 8, true) == Next::Fail)
                    break;
            bounded = bounded && turns <= 7 * DcEventStallRules::kSweepRewinds + 1;
        }
        Check(bounded, "seven places: at most 35 rounds and one retry in every order");
    }

    std::cout << "dc-event-stall-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
