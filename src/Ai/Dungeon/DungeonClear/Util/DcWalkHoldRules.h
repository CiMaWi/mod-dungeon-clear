/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWALKHOLDRULES_H
#define _PLAYERBOT_DCWALKHOLDRULES_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// ONE WALK ORDER OF THE LEADER HOLDS UNTIL ITS PULL BEGINS OR IS GIVEN UP (dungeons WJ29b). While the movement layer
// goes round creatures for a walk of the leader, it refuses every other order. The driver dropped the target after a
// second, ordered its route and was refused for minutes, while the layer walked on for the dropped target, often far
// back. Now the driver keeps to the walk and ends it itself when the way grows; a target given up is set aside here.
//
// Game-free: the glue is Util/DcWayPull.cpp; pinned by tests/dc-walk-hold-rules-selftest.cpp.
namespace DcWalkHoldRules
{
    // A pack's reach: the way may grow by this much before the walk counts as going back
    inline constexpr float kReachYd = 20.0f;
    // A way round may be this many times the way at the walk's begin
    inline constexpr float kRoundTimes = 2.0f;
    inline constexpr uint32_t kLookMs = 500;
    // A longer gap between two looks is another walk. The leader's looks come 2 to 3 s apart while the layer leads it
    // (seen live): with 2 s here each look was the first, and no walk ever grew. A fight ends the walk by itself
    // (DcFirstContact)
    inline constexpr uint32_t kGapMs = 10000;

    enum class Verdict : uint8_t
    {
        Walk,
        Grows,  // the rest of the way is longer than at the begin by more than a pack's reach
        Round,  // the way walked and its rest come to more than kRoundTimes the way at the begin
    };

    struct Walk
    {
        uint64_t goal = 0;  // a creature's GUID, or the next boss's entry for the route
        float beginYd = -1.0f;  // the first known rest of the way; negative: none yet
        float walkedYd = 0.0f;  // since then
        float x = 0.0f;
        float y = 0.0f;
        uint32_t lookMs = 0;
        bool seen = false;
    };

    struct Look
    {
        uint64_t goal = 0;
        float x = 0.0f;
        float y = 0.0f;
        float restYd = -1.0f;  // by the way; negative: no complete way was found
        float straightYd = 0.0f;
        uint32_t nowMs = 0;
    };

    // The way is searched only when a look is due
    inline bool Due(Walk const& walk, uint64_t goal, uint32_t nowMs)
    {
        return !walk.seen || walk.goal != goal || nowMs - walk.lookMs >= kLookMs;
    }

    inline Verdict Observe(Walk& walk, Look const& look)
    {
        if (!walk.seen || walk.goal != look.goal || look.nowMs - walk.lookMs > kGapMs)
        {
            walk = Walk{};
            walk.seen = true;
            walk.goal = look.goal;
            walk.x = look.x;
            walk.y = look.y;
        }
        float const dx = look.x - walk.x;
        float const dy = look.y - walk.y;
        walk.x = look.x;
        walk.y = look.y;
        walk.lookMs = look.nowMs;
        if (walk.beginYd < 0.0f)
        {
            walk.beginYd = look.restYd;
            return Verdict::Walk;
        }
        walk.walkedYd += std::sqrt(dx * dx + dy * dy);
        // Without a complete way the straight line is the least the rest can be
        float const rest = look.restYd >= 0.0f ? look.restYd : look.straightYd;
        if (rest > walk.beginYd + kReachYd)
            return Verdict::Grows;
        if (walk.walkedYd + rest > std::max(walk.beginYd * kRoundTimes, walk.beginYd + kReachYd))
            return Verdict::Round;
        return Verdict::Walk;
    }

    // A target given up from a place: not chosen again until the leader has moved on, another pull began, or the time
    // is over
    inline constexpr float kAsideYd = 30.0f;
    inline constexpr uint32_t kAsideMs = 60000;

    struct Aside
    {
        uint64_t guid = 0;
        float x = 0.0f;
        float y = 0.0f;
        uint32_t atMs = 0;
    };

    struct Asides
    {
        std::vector<Aside> list;

        bool Has(uint64_t guid, float x, float y, uint32_t nowMs) const
        {
            return std::any_of(list.begin(), list.end(),
                               [&](Aside const& a) { return a.guid == guid && Holds(a, x, y, nowMs); });
        }

        void Add(uint64_t guid, float x, float y, uint32_t nowMs)
        {
            list.erase(std::remove_if(list.begin(), list.end(),
                                      [&](Aside const& a) { return a.guid == guid || !Holds(a, x, y, nowMs); }),
                       list.end());
            list.push_back({guid, x, y, nowMs});
        }

        void PullBegan() { list.clear(); }

    private:
        static bool Holds(Aside const& a, float x, float y, uint32_t nowMs)
        {
            float const dx = x - a.x;
            float const dy = y - a.y;
            return nowMs - a.atMs < kAsideMs && dx * dx + dy * dy < kAsideYd * kAsideYd;
        }
    };
}  // namespace DcWalkHoldRules

#endif
