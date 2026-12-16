/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSECTIONRULES_H
#define _PLAYERBOT_DCSECTIONRULES_H

#include <algorithm>
#include <cstdint>
#include <vector>

// A run's sections (dungeons WD29), game-free: section k runs from boss k-1 (the entrance's arrival point for k = 1)
// to boss k, with the objective anchors whose order key lies between. The callers gather the facts: the console
// listing `dc sections` (DungeonClearCommand.cpp) from the bot-less roster and the map's creature spawns, the run's
// `section` row (WD29-ii) from the run's own roster at a boss credit, the section fixture (WD30) to know what lies
// before a section. Pinned by tests/dc-section-rules-selftest.cpp.
//
// Rules:
// - Order: the driver's (BossRosterRegistry::Apply's sort): order key ascending, an objective before a boss at an
//   equal key, the input's order otherwise. Build sorts stably by that rule, so the roster's own order is kept.
// - A skipped-by-design point makes no section and no route point; its entry is listed in Model::skipped.
// - Bosses whose kills set the same kill bit end one section (the driver counts them all done at that credit); the
//   first of them by order leads it. A boss whose kill sets no bit (`credited` false: completion by the script's boss
//   state or instance data) is its own section, which no `boss` row and so no `section` row can mark passed.
// - An anchor belongs to the section of the next boss that opens a section; anchors after the last boss join the
//   last section.
// - A creature spawn belongs to the section of its nearest route point (three-dimensional distance); a spawn equally
//   near two points goes to the earlier section. Route points: the arrival point (section 1), every boss and anchor
//   (its section) and the authored waypoint hints of a boss (that boss's section). Straight-line distance can put a
//   spawn behind a wall into a neighbouring section.
namespace DcSectionRules
{
    struct Pos
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    // One entry of the driver's roster (DungeonBossInfo, reduced to what the sections need).
    struct Point
    {
        uint32_t entry = 0;
        uint32_t encounterIndex = 0;  // the kill bit its completion keys on
        uint32_t orderKey = 0;        // BossOrderKey
        bool boss = false;            // a boss; else an objective anchor
        bool credited = false;        // a boss whose kill sets its kill bit (the `boss` row's credit)
        bool skip = false;            // skipped by design: never driven
        uint32_t eventId = 0;         // an objective's scripted event, 0 = none
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    // An authored waypoint hint on the way to a boss.
    struct Hint
    {
        uint32_t bossEntry = 0;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    struct Section
    {
        uint32_t number = 0;                  // 1-based
        std::vector<Point> bosses;            // the leading boss first, then the bosses sharing its kill bit
        std::vector<Point> anchors;           // the objective anchors inside the section
        Pos start;                            // the previous section's leading boss, or the arrival point
        std::vector<uint32_t> bossesBefore;   // entries of the bosses of the earlier sections, in order
        std::vector<uint32_t> latchesBefore;  // entries of the objective anchors of the earlier sections
        std::vector<uint32_t> eventsBefore;   // scripted events of those anchors (event ids, nonzero)
        bool credited = false;                // its end writes a `boss` row (the leading boss sets a kill bit)
        uint32_t encounterIndex = 0;          // the leading boss's kill bit
    };

    struct RoutePoint
    {
        uint32_t section = 0;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    struct Model
    {
        std::vector<Section> sections;
        std::vector<RoutePoint> route;  // by section, the arrival point first
        std::vector<uint32_t> skipped;  // entries skipped by design

        // The section whose end a credit of `encounterIndex` marks, 0 = none.
        uint32_t SectionOfBoss(uint32_t encounterIndex) const
        {
            for (Section const& s : sections)
                if (s.credited && s.encounterIndex == encounterIndex)
                    return s.number;
            return 0;
        }

        // The section of a creature spawn, 0 when there are no sections.
        uint32_t SectionOfSpawn(float x, float y, float z) const
        {
            uint32_t best = 0;
            double bestDist = 0.0;
            for (RoutePoint const& p : route)
            {
                double const dx = double(p.x) - x;
                double const dy = double(p.y) - y;
                double const dz = double(p.z) - z;
                double const dist = dx * dx + dy * dy + dz * dz;
                if (!best || dist < bestDist)
                {
                    best = p.section;
                    bestDist = dist;
                }
            }
            return best;
        }
    };

    // The sections of a roster (any order; sorted into the driver's), its arrival point and its authored hints.
    // `starts`: authored section starts, each named by the boss it follows (`bossEntry`, the previous section's
    // leading boss): that section starts there instead of at the boss's spawn, for a boss that stands where the
    // party's floor does not reach (dungeons WD23-iii: DM east's section-2 boss on a pool floor, every route from its
    // spawn 75 yd short of the next boss).
    inline Model Build(std::vector<Point> points, Pos const& arrival, std::vector<Hint> const& hints,
                       std::vector<Hint> const& starts = {})
    {
        std::stable_sort(points.begin(), points.end(),
                         [](Point const& l, Point const& r)
                         {
                             if (l.orderKey != r.orderKey)
                                 return l.orderKey < r.orderKey;
                             return !l.boss && r.boss;
                         });

        Model model;
        std::vector<Point> pendingAnchors;
        for (Point const& p : points)
        {
            if (p.skip)
            {
                model.skipped.push_back(p.entry);
                continue;
            }
            if (!p.boss)
            {
                pendingAnchors.push_back(p);
                continue;
            }
            Section* joined = nullptr;
            if (p.credited)
                for (Section& s : model.sections)
                    if (s.credited && s.encounterIndex == p.encounterIndex)
                        joined = &s;
            if (joined)
            {
                joined->bosses.push_back(p);
                continue;
            }
            Section s;
            s.number = static_cast<uint32_t>(model.sections.size() + 1);
            s.bosses.push_back(p);
            s.anchors = std::move(pendingAnchors);
            pendingAnchors.clear();
            s.credited = p.credited;
            s.encounterIndex = p.encounterIndex;
            model.sections.push_back(std::move(s));
        }
        if (model.sections.empty())
            return model;
        for (Point const& a : pendingAnchors)
            model.sections.back().anchors.push_back(a);

        // Starts and what lies before each section.
        std::vector<uint32_t> bosses;
        std::vector<uint32_t> latches;
        std::vector<uint32_t> events;
        for (size_t i = 0; i < model.sections.size(); ++i)
        {
            Section& s = model.sections[i];
            if (i)
            {
                Point const& prev = model.sections[i - 1].bosses.front();
                s.start = {prev.x, prev.y, prev.z};
                for (Hint const& h : starts)
                    if (h.bossEntry == prev.entry)
                        s.start = {h.x, h.y, h.z};
            }
            else
                s.start = arrival;
            s.bossesBefore = bosses;
            s.latchesBefore = latches;
            s.eventsBefore = events;
            for (Point const& b : s.bosses)
                bosses.push_back(b.entry);
            for (Point const& a : s.anchors)
            {
                latches.push_back(a.entry);
                if (a.eventId)
                    events.push_back(a.eventId);
            }
        }

        // Route points, by section (a tie goes to the earlier).
        model.route.push_back({1u, arrival.x, arrival.y, arrival.z});
        for (Section const& s : model.sections)
        {
            for (Point const& b : s.bosses)
                model.route.push_back({s.number, b.x, b.y, b.z});
            for (Point const& a : s.anchors)
                model.route.push_back({s.number, a.x, a.y, a.z});
            for (Hint const& h : hints)
                for (Point const& b : s.bosses)
                    if (b.entry == h.bossEntry)
                        model.route.push_back({s.number, h.x, h.y, h.z});
        }
        return model;
    }

    // The `section` row's watch, kept on the run owner: a boss credit arms the passed section, the party's next
    // fight start writes it. A fight still running at the credit (the boss's own, with its adds) starts nothing, so
    // only the next pull counts. The last section ends at the run's `end done` and `leave` rows instead.
    struct Watch
    {
        uint32_t pending = 0;  // the section a credit passed, not yet written
    };

    // A credit ended section `number` of `count` (0: the credit is no section's end and changes nothing). The last
    // section's credit ends the watch. Returns the section to write at once, 0 = none: a section still pending
    // when another section's boss is credited (both bosses died in one fight, no pull came between) is passed,
    // since its party fought on into another section and killed that section's boss (dungeons WD29-31 review).
    inline uint32_t OnBossDown(Watch& watch, uint32_t number, uint32_t count)
    {
        if (!number)
            return 0;
        uint32_t const passed = watch.pending != number ? watch.pending : 0;
        watch.pending = number < count ? number : 0;
        return passed;
    }

    // The observer's look; `fightStarted` = the party's fight began since the last look. The section to write, or 0.
    inline uint32_t OnLook(Watch& watch, bool fightStarted)
    {
        if (!watch.pending || !fightStarted)
            return 0;
        uint32_t const number = watch.pending;
        watch.pending = 0;
        return number;
    }
}

#endif  // _PLAYERBOT_DCSECTIONRULES_H
