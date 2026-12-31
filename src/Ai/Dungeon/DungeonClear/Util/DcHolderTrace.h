/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DC_HOLDER_TRACE_H
#define _DC_HOLDER_TRACE_H

#include <atomic>
#include <chrono>

#include "DcEngageGeometry.h"
#include "DcTickMemo.h"
#include "Log.h"
#include "Player.h"
#include "Timer.h"
#include "Unit.h"

// TEMPORARY (dungeons-5 DN17): the old and the new rule side by side in one run. Removed after the closing run.
// The new rule answers. A way search only the old rule needs is made too and timed, so
//   old cost of a call = its time - the searches only the new rule made,
//   new cost of a call = its time - the searches only the old rule made.
namespace DcHolderTrace
{
using Clock = std::chrono::steady_clock;

inline double UsSince(Clock::time_point began)
{
    return std::chrono::duration<double, std::micro>(Clock::now() - began).count();
}

// One call of the assist camp action.
struct Call
{
    Player* bot;
    Clock::time_point began = Clock::now();
    double oldOnlyUs = 0.0;
    double newOnlyUs = 0.0;
    std::uint32_t shared = 0;
    std::uint32_t oldOnly = 0;
    std::uint32_t newOnly = 0;
    std::uint32_t stale = 0;  // the old memo's answer came from an earlier step and was no longer true
    Call* outer;

    static Call*& Current()
    {
        static thread_local Call* current = nullptr;
        return current;
    }

    explicit Call(Player* player) : bot(player), outer(Current()) { Current() = this; }

    ~Call()
    {
        Current() = outer;
        double const us = UsSince(began);
        if (!shared && !oldOnly && !newOnly && us < 20000.0)
            return;
        LOG_INFO("playerbots",
                 "[HolderTrace] assist bot={} map={} old_us={:.0f} new_us={:.0f} shared={} old_only={} new_only={} "
                 "stale={}",
                 bot->GetGUID().GetCounter(), bot->GetMapId(), us - newOnlyUs, us - oldOnlyUs, shared, oldOnly, newOnly,
                 stale);
    }

    Call(Call const&) = delete;
    Call& operator=(Call const&) = delete;
};

// A line per wrong answer. The first comparison of each kind is turned round on purpose, to show that a difference
// is seen: a run must hold one planted line per kind and no other.
inline void Compare(char const* kind, std::atomic<bool>& planted, Player* bot, bool oldAnswer, bool newAnswer)
{
    bool const plant = !planted.exchange(true);
    if ((plant ? !oldAnswer : oldAnswer) != newAnswer)
        LOG_INFO("playerbots", "[HolderTrace] diff kind={} planted={} bot={} map={} old={} new={}", kind, plant ? 1 : 0,
                 bot->GetGUID().GetCounter(), bot->GetMapId(), oldAnswer ? 1 : 0, newAnswer ? 1 : 0);
}

// The old window: every answer is dropped 50 ms after the first use.
inline void OldFresh(DcTickMemo& m, std::uint32_t now)
{
    if (m.old.stampMs != 0 && getMSTimeDiff(m.old.stampMs, now) <= 50)
        return;
    m.old = DcTickMemo::OldWindow{};
    m.old.stampMs = now ? now : 1;
}

template <typename Entries>
int Find(Entries const& entries, std::uint8_t count, std::uint64_t key)
{
    for (std::uint8_t i = 0; i < count; ++i)
        if (entries[i].guid == key)
            return entries[i].reachable;
    return -1;
}

inline void Store(DcTickMemo::LevelReachableEntry* entries, std::uint8_t& count, std::uint64_t key, bool reachable)
{
    if (count < DcTickMemo::kLevelReachableSlots)
        entries[count++] = {key, static_cast<std::uint8_t>(reachable ? 1 : 0)};
}

inline bool LevelReachable(Player* bot, DcTickMemo& m, Unit* u)
{
    static std::atomic<bool> planted{false};
    std::uint64_t const key = u->GetGUID().GetRawValue();
    int const known = Find(m.levelReachable, m.levelReachableCount, key);
    int const oldKnown = Find(m.old.levelReachable, m.old.levelReachableCount, key);
    if (known >= 0 && oldKnown >= 0)
        return known != 0;

    Clock::time_point const began = Clock::now();
    bool const searched = DcEngageGeometry::IsLevelReachable(bot, u);
    double const us = UsSince(began);
    Call* const call = Call::Current();
    if (known < 0)
        Store(m.levelReachable, m.levelReachableCount, key, searched);
    if (oldKnown < 0)
        Store(m.old.levelReachable, m.old.levelReachableCount, key, searched);
    if (known >= 0)
    {
        if (call)
        {
            ++call->oldOnly;
            call->oldOnlyUs += us;
        }
        Compare("level", planted, bot, searched, known != 0);
        return known != 0;
    }
    if (call && oldKnown >= 0)
    {
        ++call->newOnly;
        call->newOnlyUs += us;
        call->stale += (oldKnown != 0) != searched ? 1 : 0;
    }
    else if (call)
        ++call->shared;
    return searched;
}

// The search for a holder: both rules asked, first and second in turn.
template <typename OldRule, typename NewRule>
bool Held(Player* p, std::size_t refs, OldRule const& oldRule, NewRule const& newRule)
{
    static std::atomic<bool> planted{false};
    static std::atomic<std::uint32_t> calls{0};
    if (!refs)
        return newRule();
    bool const oldFirst = calls.fetch_add(1) % 2 == 0;
    bool oldAnswer = false;
    double oldUs = 0.0;
    auto const askOld = [&]
    {
        Clock::time_point const began = Clock::now();
        oldAnswer = oldRule();
        oldUs = UsSince(began);
    };
    if (oldFirst)
        askOld();
    Clock::time_point const began = Clock::now();
    bool const newAnswer = newRule();
    double const newUs = UsSince(began);
    if (!oldFirst)
        askOld();
    LOG_INFO("playerbots", "[HolderTrace] held bot={} map={} refs={} old_us={:.0f} new_us={:.0f} first={}",
             p->GetGUID().GetCounter(), p->GetMapId(), refs, oldUs, newUs, oldFirst ? "old" : "new");
    Compare("held", planted, p, oldAnswer, newAnswer);
    return newAnswer;
}
}  // namespace DcHolderTrace

#endif  // _DC_HOLDER_TRACE_H
