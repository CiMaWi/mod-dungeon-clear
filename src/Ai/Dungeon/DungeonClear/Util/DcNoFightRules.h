/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCNOFIGHTRULES_H
#define _PLAYERBOT_DCNOFIGHTRULES_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// A creature nobody can reach is no fight (dungeons WF1b, WF.5), game-free so a selftest proves it
// (tests/dc-no-fight-rules-selftest.cpp).
//
// The shape: a creature on a scrap of floor the party has no route to enters combat with it, evades where it stands and
// never comes. Its combat flag never ends in an instance, the members' spells renew it after every force-clear, and
// the leader's combat engine keeps it as its target: the party stood there until the server stopped.
//
// The rules:
// - Note: a creature that evades where it stands and that no member has a route to is no fight. The run remembers it.
//   A route is one that a fight's approach takes: the creature on a walkway over a swimming party had one of 460 yd,
//   which neither side walks, and the leader stood under it for good (water-movement WM17b).
//   One that moves, that a member can reach, or that fights on without evading is an ordinary fight, whatever was
//   remembered. A boss is never judged: the at-boss path takes it, from the route's end if need be.
// - ToAsk, AskNearest: only the kAskMost members nearest to it and within kAskYards search for a route, so a creature
//   nobody reaches costs a raid no more than a party. With none that near, nobody asks.
// - Hidden: a creature, boss or not, that the party cannot see or that is immune to players is no fight at once,
//   without a route search, and an ordinary one in the look it comes out. A boss that already fights is left to its
//   script: that is a phase of its fight.
// - Lying and holding: a creature, boss or not, that nobody can select, that neither moves nor strikes nor casts, while
//   no other creature fights the party, is no fight after kLyingMs, judged by the time alone without a route search.
//   It is an ordinary one again at once when any of that ends.
// - The caller has every member leave a remembered creature alone, so nobody renews its combat, and drives on under its
//   flag.
// - WaitStep, RestSpot: a party that must rest while such a creature holds it goes back along its way until it is clear
//   of the creature, and rests there. The wait is bounded: past kWaitBoundMs the party goes on as it is.
namespace DcNoFightRules
{
    constexpr uint32_t kTickMs = 500;           // a member looks at what holds it this often
    constexpr uint32_t kProbeMs = 5000;         // the routes to one creature are asked again after this
    constexpr uint32_t kFightsOnMs = 5000;      // in combat without evading for this long: it fights
    constexpr uint32_t kLeaveMs = 60000;        // a member leaves it alone this long after its last look: longer than a
                                                // meal, in which it does not look
    constexpr float kClearYards = 35.0f;        // this far from it the party is out of its reach
    constexpr float kAskYards = 100.0f;         // as far as a member looks at what holds it (DC_ENGAGEMENT_RADIUS)
    constexpr std::size_t kAskMost = 5;         // a party's worth of route searches
    constexpr uint32_t kWaitBoundMs = 60000;    // the longest wait for rest while it holds the party
    constexpr uint32_t kWaitGapMs = 10000;      // free of it, or not waiting, for this long ends the wait
    constexpr uint32_t kLyingMs = 60000;        // lying and holding the party for this long: no fight

    struct Seen
    {
        bool boss = false;
        bool evading = false;
        bool moving = false;
        bool goingHome = false;     // its fight is over and it returns to its spawn: such a look says nothing
        bool inCombat = false;
        bool invisible = false;
        bool immune = false;        // ...to players
        bool unselectable = false;
        bool acts = false;          // it strikes somebody or casts
        bool othersFight = false;   // another creature fights the party
    };

    inline bool Hidden(Seen const& seen)
    {
        return (seen.invisible || seen.immune) && !(seen.boss && seen.inCombat);
    }

    enum class Route : uint8_t
    {
        NotAsked,
        None,   // no member reaches it, not even from a route's end
        Some,
    };

    struct Mark
    {
        uint64_t guid = 0;
        bool asked = false;         // the routes were asked since it last moved
        uint32_t askedMs = 0;       // ...and when
        uint32_t fightsSinceMs = 0; // in combat without evading since; 0 = not
        bool noFight = false;
        bool hidden = false;        // ...because it was Hidden
        uint32_t lyingSinceMs = 0;  // lying and holding since; 0 = not
    };

    struct Wait
    {
        uint32_t sinceMs = 0;   // 0 = no wait
        uint32_t heldMs = 0;    // the last tick of the wait at which the party was held
        bool over = false;      // the bound ran out
    };

    struct Memory
    {
        std::vector<Mark> marks;
        Wait wait;
        uint32_t stepMs = 0;    // the last step back
    };

    // The members to ask for a route: indices into their distances to the creature, the nearest first.
    inline std::vector<std::size_t> ToAsk(std::vector<float> const& yards)
    {
        std::vector<std::size_t> within;
        for (std::size_t i = 0; i < yards.size(); ++i)
            if (yards[i] <= kAskYards)
                within.push_back(i);
        std::stable_sort(within.begin(), within.end(),
                         [&yards](std::size_t a, std::size_t b) { return yards[a] < yards[b]; });
        if (within.size() > kAskMost)
            within.resize(kAskMost);
        return within;
    }

    // The routes' answer, searching no further than the first member that has one.
    template <typename Reaches>
    Route AskNearest(std::vector<float> const& yards, Reaches&& reaches)
    {
        Route route = Route::NotAsked;
        for (std::size_t const i : ToAsk(yards))
        {
            if (reaches(i))
                return Route::Some;
            route = Route::None;
        }
        return route;
    }

    inline Mark const* Find(Memory const& memory, uint64_t guid)
    {
        for (Mark const& mark : memory.marks)
            if (mark.guid == guid)
                return &mark;
        return nullptr;
    }

    inline bool IsNoFight(Memory const& memory, uint64_t guid)
    {
        Mark const* const mark = Find(memory, guid);
        return mark && mark->noFight;
    }

    inline bool AnyNoFight(Memory const& memory)
    {
        return std::any_of(memory.marks.begin(), memory.marks.end(), [](Mark const& mark) { return mark.noFight; });
    }

    // Are the routes to the creature to be asked now (a path search per member)?
    inline bool RouteDue(Memory const& memory, uint64_t guid, Seen const& seen, uint32_t now)
    {
        if (seen.boss || seen.moving || seen.goingHome || Hidden(seen))
            return false;
        Mark const* const mark = Find(memory, guid);
        if (mark && mark->lyingSinceMs && !seen.evading)
            return false;           // judged by its time, not by a route
        if (!mark || mark->hidden)
            return seen.evading;
        return (mark->noFight || seen.evading) && (!mark->asked || now - mark->askedMs >= kProbeMs);
    }

    // One look at a creature, with the routes' answer when it was asked. Is it no fight?
    inline bool Note(Memory& memory, uint64_t guid, Seen const& seen, Route route, uint32_t now)
    {
        auto const it = std::find_if(memory.marks.begin(), memory.marks.end(),
                                     [guid](Mark const& mark) { return mark.guid == guid; });
        if (Hidden(seen))
        {
            Mark& mark = it == memory.marks.end() ? memory.marks.emplace_back() : *it;
            mark = Mark{guid};
            mark.noFight = true;
            mark.hidden = true;
            return true;
        }
        if (it != memory.marks.end() && it->hidden)
            *it = Mark{guid};       // it came out
        // A boss's evading says nothing here; any other evading creature is judged by its routes.
        if (seen.unselectable && !seen.acts && !seen.othersFight && !seen.moving && !seen.goingHome &&
            (seen.boss || !seen.evading))
        {
            Mark& mark = it == memory.marks.end() ? memory.marks.emplace_back() : *it;
            mark.guid = guid;
            if (!mark.lyingSinceMs)
                mark.lyingSinceMs = now ? now : 1;
            if (now - mark.lyingSinceMs >= kLyingMs)
                mark.noFight = true;
            return mark.noFight;
        }
        if (it != memory.marks.end() && it->lyingSinceMs)
            *it = Mark{guid};       // it got up, or something else fights
        if (seen.goingHome && !seen.boss)
            return it != memory.marks.end() && it->noFight;
        if (seen.boss || seen.moving)
        {
            // It stays known, so that every member that left it alone learns of it at its next look.
            if (it != memory.marks.end())
                *it = Mark{it->guid};
            return false;
        }
        if (it == memory.marks.end())
        {
            if (route == Route::NotAsked)
                return false;
            Mark mark;
            mark.guid = guid;
            mark.asked = true;
            mark.askedMs = now;
            mark.noFight = route == Route::None && seen.evading;
            memory.marks.push_back(mark);
            return mark.noFight;
        }
        Mark& mark = *it;
        if (!seen.inCombat || seen.evading)
            mark.fightsSinceMs = 0;
        else if (!mark.fightsSinceMs)
            mark.fightsSinceMs = now ? now : 1;
        else if (now - mark.fightsSinceMs >= kFightsOnMs)
            mark.noFight = false;
        if (route != Route::NotAsked)
        {
            mark.asked = true;
            mark.askedMs = now;
            if (route == Route::Some)
                mark.noFight = false;
            else if (seen.evading)
                mark.noFight = true;
        }
        return mark.noFight;
    }

    // One tick of the leader waiting for rest; `held`: a no-fight creature holds a member in combat. True once, when
    // the bound runs out.
    inline bool WaitStep(Wait& wait, uint32_t now, bool held)
    {
        if (wait.sinceMs && now - wait.heldMs >= kWaitGapMs)
            wait = Wait{};
        if (!held)
            return false;
        if (!wait.sinceMs)
            wait.sinceMs = now ? now : 1;
        wait.heldMs = now;
        if (wait.over || now - wait.sinceMs < kWaitBoundMs)
            return false;
        wait.over = true;
        return true;
    }

    constexpr std::size_t kNoSpot = static_cast<std::size_t>(-1);

    // Where on the way walked so far the party rests: the newest point clear of the creatures; without one the point
    // farthest from them, if it is farther than where the leader stands. `distances`: each point's yards to the nearest
    // such creature, oldest first; `here`: the leader's own. kNoSpot: it rests where it stands.
    inline std::size_t RestSpot(std::vector<float> const& distances, float here)
    {
        if (here >= kClearYards)
            return kNoSpot;
        std::size_t best = kNoSpot;
        for (std::size_t i = distances.size(); i-- > 0;)
        {
            if (distances[i] >= kClearYards)
                return i;
            if (distances[i] > here + 5.0f && (best == kNoSpot || distances[i] > distances[best]))
                best = i;
        }
        return best;
    }
}  // namespace DcNoFightRules

#endif  // _PLAYERBOT_DCNOFIGHTRULES_H
