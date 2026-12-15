/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCHANDINRULES_H
#define _PLAYERBOT_DCHANDINRULES_H

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// The game-free rule for quests handed in during a run (dungeons WD28, WD.33). Where the driver begins its next point
// (a boss or objective committed: DungeonClearAdvanceAction's boss change, the run's first included) it stamps the
// point with the tank's position; each member then lists the quests it holds complete whose ender stands on the
// dungeon's map (mod-playerbots' DungeonQuests::EndersInside) and measures each ender from that point. A member hands
// in one quest at a time, the nearest living ender within the bound first; an ender farther off lies off the route and
// its quest stays held (WD27's `quests_held` counts it). The party waits for a member that is handing in, as it waits
// for loot, but never longer than the wait from the member's first pick at the point: then the member gives up the
// rest of its list until the next point. No quest means no wait. Pinned by tests/dc-handin-rules-selftest.cpp.
namespace DcHandInRules
{
    // The world log row's word (`DungeonRun handin`, index the quest, value the seconds from the pick to the reward)
    inline constexpr char const* ROW_WORD = "handin";

    // The bound and the wait are tunings (DungeonClear.HandInBoundYards, DungeonClear.HandInWaitSeconds; their
    // defaults and reasons in Settings/DcSettingsRegistry.h)

    // The driver's point, stamped on the run's owner: a fresh id for every point of every run (0: none yet)
    struct Point
    {
        uint32_t id = 0;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    // A quest the member holds complete with an ender on the dungeon's map
    struct Candidate
    {
        uint32_t quest = 0;
        uint64_t ender = 0;   // the ender's guid (raw), carried for the driver
        float yards = 0.0f;   // the ender's distance from the point
        bool alive = true;    // a living creature, a spawned object
    };

    // Who hands in: the nearest living candidate within the bound; -1 for none
    inline int Pick(std::vector<Candidate> const& list, float boundYards)
    {
        int best = -1;
        for (std::size_t i = 0; i < list.size(); ++i)
        {
            Candidate const& candidate = list[i];
            if (!candidate.alive || candidate.yards > boundYards)
                continue;
            if (best < 0 || candidate.yards < list[static_cast<std::size_t>(best)].yards)
                best = static_cast<int>(i);
        }
        return best;
    }

    // A member's hand-ins at one point
    struct Plan
    {
        uint32_t point = 0;            // the Point id the list was made for
        std::vector<Candidate> list;   // left to hand in at this point
        uint32_t quest = 0;            // the quest being handed in, 0 for none
        uint64_t ender = 0;            // its ender
        uint32_t pickMs = 0;           // when it was picked
        bool window = false;           // opened by the point's first pick
        uint32_t windowMs = 0;
    };

    // A member's state: its plan, and on the run's owner the point it stamped
    struct State
    {
        Point point;
        Plan plan;
    };

    // A new point: its list replaces the old one, nothing is handed in, the window is closed
    inline void Begin(Plan& plan, uint32_t point, std::vector<Candidate> list)
    {
        plan = Plan{};
        plan.point = point;
        plan.list = std::move(list);
    }

    inline bool WindowOpen(Plan const& plan, uint32_t nowMs, uint32_t waitMs)
    {
        return plan.window && nowMs - plan.windowMs < waitMs;
    }

    // The member's quest now: the one it is handing in, else the next pick, the first of the point opening the window.
    // 0 for none: nothing within the bound, or the window ran out (the list is dropped, its quests stay held)
    inline uint32_t Next(Plan& plan, float boundYards, uint32_t nowMs, uint32_t waitMs)
    {
        if (plan.window && !WindowOpen(plan, nowMs, waitMs))
        {
            plan.list.clear();
            plan.quest = 0;
            plan.ender = 0;
            return 0;
        }
        if (plan.quest)
            return plan.quest;
        int const pick = Pick(plan.list, boundYards);
        if (pick < 0)
            return 0;
        Candidate const& candidate = plan.list[static_cast<std::size_t>(pick)];
        plan.quest = candidate.quest;
        plan.ender = candidate.ender;
        plan.pickMs = nowMs;
        if (!plan.window)
        {
            plan.window = true;
            plan.windowMs = nowMs;
        }
        return plan.quest;
    }

    // A quest's hand-in ended, done or given up: it leaves the list with every ender of it, and frees the member
    inline void End(Plan& plan, uint32_t quest)
    {
        std::vector<Candidate> left;
        left.reserve(plan.list.size());
        for (Candidate const& candidate : plan.list)
            if (candidate.quest != quest)
                left.push_back(candidate);
        plan.list = std::move(left);
        if (plan.quest == quest)
        {
            plan.quest = 0;
            plan.ender = 0;
        }
    }

    // Whether the party waits for this member: a quest picked and its window open
    inline bool Waiting(Plan const& plan, uint32_t nowMs, uint32_t waitMs)
    {
        return plan.quest != 0 && WindowOpen(plan, nowMs, waitMs);
    }

    // One tick of a member's hand-in
    enum class Act : uint8_t
    {
        Walk,    // to the ender
        HandIn,  // within reach: the game's hand-in
        GiveUp,  // the ender is gone or dead, the quest no longer complete, or the window ran out
    };

    inline Act Decide(bool ready, bool windowOpen, float yardsToEnder, float reachYards)
    {
        if (!ready || !windowOpen)
            return Act::GiveUp;
        return yardsToEnder <= reachYards ? Act::HandIn : Act::Walk;
    }

    // The row's value: whole seconds from the pick (the walk included)
    inline uint32_t Seconds(uint32_t pickMs, uint32_t nowMs)
    {
        return (nowMs - pickMs) / 1000;
    }
}  // namespace DcHandInRules

#endif
