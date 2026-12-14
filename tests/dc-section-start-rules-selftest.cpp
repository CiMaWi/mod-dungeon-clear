/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the section fixture's plan (src/Ai/Dungeon/DungeonClear/Util/DcSectionStartRules.h, dungeons
// WD30): k = 1 completes nothing; what lies before k is a subset of what lies before k+1; section k's own bosses,
// anchors, events and spawns are never touched; a shared kill bit is credited once; every refusal has a reason and a
// refused k plans nothing; a conditional event counts by the section it ends in; the settle waits for quiet, ends at
// its cap, and k = 1 starts at once. Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>`
// (tests/selftests.json).
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcSectionStartRules.h"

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

using DcSectionRules::Point;
using DcSectionRules::Pos;
using DcSectionStartRules::Event;
using DcSectionStartRules::Plan;

Point Boss(uint32_t entry, uint32_t bit, uint32_t order, float x, bool credited = true)
{
    Point p;
    p.entry = entry;
    p.encounterIndex = bit;
    p.orderKey = order;
    p.boss = true;
    p.credited = credited;
    p.x = x;
    return p;
}

Point Anchor(uint32_t entry, uint32_t order, float x, uint32_t eventId)
{
    Point p;
    p.entry = entry;
    p.orderKey = order;
    p.eventId = eventId;
    p.x = x;
    return p;
}

bool Has(std::vector<uint32_t> const& list, uint32_t value)
{
    return std::find(list.begin(), list.end(), value) != list.end();
}

bool Subset(std::vector<uint32_t> const& small, std::vector<uint32_t> const& big)
{
    for (uint32_t const value : small)
        if (!Has(big, value))
            return false;
    return true;
}

bool Empty(Plan const& plan)
{
    return plan.bossEntries.empty() && !plan.creditMask && plan.latches.empty() && plan.events.empty() &&
           plan.conditionalDone.empty();
}

// A line of bosses along x: 100 (bit 0) at x 100, an anchor 900 (event 7) at x 150, 200 and 201 sharing bit 1 at
// x 200 and 210, 300 (no bit: done by its script) at x 300, 400 (bit 3) at x 400. Sections: 1 = {100}, 2 = {900 anchor,
// 200+201}, 3 = {300}, 4 = {400}. Arrival at x 0.
DcSectionRules::Model Line()
{
    std::vector<Point> points = {Boss(100, 0, 1, 100.0f), Anchor(900, 2, 150.0f, 7), Boss(200, 1, 3, 200.0f),
                                 Boss(201, 1, 4, 210.0f), Boss(300, 2, 5, 300.0f, false), Boss(400, 3, 6, 400.0f)};
    return DcSectionRules::Build(points, Pos{0.0f, 0.0f, 0.0f}, {});
}

Event Ev(uint32_t id, bool conditional, uint32_t bossEntry, bool hasEnd, Pos end)
{
    Event e;
    e.id = id;
    e.conditional = conditional;
    e.bossEntry = bossEntry;
    e.hasEnd = hasEnd;
    e.end = end;
    return e;
}

std::vector<Event> Events()
{
    // 11 ends near boss 100 (section 1), 12 near 300 (section 3), 13 has no place, 7 is the anchor's (anchored);
    // 14 ends near boss 300 (section 3) but follows boss 100 (section 1): the boss decides; 15 follows an entry of no
    // section and ends near boss 100: its place decides.
    Event a = Ev(11, true, 0, true, Pos{95.0f, 0.0f, 0.0f});
    Event b = Ev(12, true, 0, true, Pos{305.0f, 0.0f, 0.0f});
    Event c = Ev(13, true, 0, false, Pos{});
    Event d = Ev(7, false, 0, true, Pos{150.0f, 0.0f, 0.0f});
    Event e = Ev(14, true, 100, true, Pos{300.0f, 0.0f, 0.0f});
    Event f = Ev(15, true, 999, true, Pos{100.0f, 0.0f, 0.0f});
    return {a, b, c, d, e, f};
}
}

int main()
{
    DcSectionRules::Model const model = Line();
    std::vector<Event> const events = Events();
    Check(model.sections.size() == 4, "the line has four sections");

    // k = 1 completes nothing and starts at the arrival point.
    Plan const one = DcSectionStartRules::PlanFor(model, 1, events);
    Check(one.refusal.empty(), "k = 1 is not refused");
    Check(Empty(one), "k = 1 completes nothing");
    Check(one.start.x == 0.0f, "k = 1 starts at the arrival point");

    // k = 2: boss 100 and its bit; event 11 (ends in section 1); section 2's anchor and event untouched.
    Plan const two = DcSectionStartRules::PlanFor(model, 2, events);
    Check(two.bossEntries == std::vector<uint32_t>{100}, "k = 2 kills boss 100 only");
    Check(two.creditMask == 0x1u, "k = 2 credits bit 0");
    Check(two.latches == std::vector<uint32_t>{100}, "k = 2 latches boss 100 only");
    Check(two.events == (std::vector<uint32_t>{11, 14, 15}) &&
              two.conditionalDone == (std::vector<uint32_t>{11, 14, 15}),
          "k = 2 completes the conditional events of section 1 (by place, by its boss, by place for an unknown boss)");
    Check(two.start.x == 100.0f, "k = 2 starts at boss 100");

    // k = 3: the shared bit once, the anchor latched with its event.
    Plan const three = DcSectionStartRules::PlanFor(model, 3, events);
    Check(three.creditMask == 0x3u, "k = 3 credits bits 0 and 1");
    Check(DcSectionStartRules::Bits(three.creditMask) == 2, "a shared kill bit counts once");
    Check(Has(three.bossEntries, 200) && Has(three.bossEntries, 201), "both bosses sharing a bit are killed");
    Check(Has(three.latches, 900) && Has(three.events, 7), "the earlier anchor and its event are done");
    Check(!Has(three.conditionalDone, 7), "an anchored event is not latched as conditional");
    Check(!Has(three.events, 12), "the event ending in section 3 is section 3's own");
    Check(three.start.x == 200.0f, "k = 3 starts at the leading boss of section 2");

    // k = 4: the boss without a bit is killed but sets no bit; event 12 now lies before.
    Plan const four = DcSectionStartRules::PlanFor(model, 4, events);
    Check(Has(four.bossEntries, 300) && four.creditMask == 0x3u, "a boss without a kill bit is killed, no bit set");
    Check(Has(four.conditionalDone, 12), "k = 4 completes the event ending in section 3");
    Check(!Has(four.events, 13), "an event without a place is never done");

    // Monotone, and section k's own content untouched, for every k.
    for (uint32_t k = 1; k <= 4; ++k)
    {
        Plan const now = DcSectionStartRules::PlanFor(model, k, events);
        DcSectionRules::Section const& own = model.sections[k - 1];
        for (Point const& boss : own.bosses)
        {
            Check(!Has(now.bossEntries, boss.entry) && !Has(now.latches, boss.entry),
                  "k = " + std::to_string(k) + ": its own boss is untouched");
            if (boss.credited)
                Check(!(now.creditMask & (1u << boss.encounterIndex)),
                      "k = " + std::to_string(k) + ": its own kill bit is not credited");
        }
        for (Point const& anchor : own.anchors)
            Check(!Has(now.latches, anchor.entry) && (!anchor.eventId || !Has(now.events, anchor.eventId)),
                  "k = " + std::to_string(k) + ": its own anchor and event are untouched");
        for (DcSectionRules::Point const& boss : own.bosses)
            Check(!DcSectionStartRules::Before(model, k, Pos{boss.x, boss.y, boss.z}),
                  "k = " + std::to_string(k) + ": a spawn at its own boss is not removed");
        Check(DcSectionStartRules::Before(model, k, Pos{1000.0f, 0.0f, 0.0f}) == false,
              "k = " + std::to_string(k) + ": a spawn of the last section is never removed");
        if (k < 4)
        {
            Plan const next = DcSectionStartRules::PlanFor(model, k + 1, events);
            Check(Subset(now.bossEntries, next.bossEntries) && Subset(now.latches, next.latches) &&
                      Subset(now.events, next.events) && (now.creditMask & next.creditMask) == now.creditMask,
                  "before(" + std::to_string(k) + ") is a subset of before(" + std::to_string(k + 1) + ")");
            for (float x : {0.0f, 99.0f, 160.0f, 250.0f, 350.0f})
                Check(!DcSectionStartRules::Before(model, k, Pos{x, 0.0f, 0.0f}) ||
                          DcSectionStartRules::Before(model, k + 1, Pos{x, 0.0f, 0.0f}),
                      "a spawn before k is before k+1");
        }
    }

    // Refusals: each with a reason, each planning nothing.
    for (uint32_t k : {0u, 5u, 99u})
    {
        Plan const refused = DcSectionStartRules::PlanFor(model, k, events);
        Check(!refused.refusal.empty() && Empty(refused), "k = " + std::to_string(k) + " is refused with nothing done");
    }
    Plan const none = DcSectionStartRules::PlanFor(DcSectionRules::Model{}, 1, events);
    Check(!none.refusal.empty() && Empty(none), "a map without sections is refused with nothing done");
    Check(!DcSectionStartRules::Before(DcSectionRules::Model{}, 3, Pos{}), "no sections: no spawn lies before");

    // Scripted steps: an event is done by its end state where the fixture can set it, else the start is refused.
    using DcSectionStartRules::Step;
    using DcSectionStartRules::StepKind;
    auto const with = [&events](Event changed)
    {
        std::vector<Event> list;
        for (Event const& e : events)
            if (e.id != changed.id)
                list.push_back(e);
        list.push_back(changed);
        return list;
    };
    Event anchored = events[3];  // event 7, the anchor of section 2
    anchored.name = "anchored";
    anchored.steps = {{StepKind::Travel, 0}, {StepKind::Talk, 0}, {StepKind::Kill, 555}};
    Plan const talk3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Check(!talk3.refusal.empty() && talk3.refusal.find("event 7") != std::string::npos && Empty(talk3) &&
              talk3.killEntries.empty() && talk3.useEvents.empty(),
          "an earlier event ending after a talk is refused, naming it, with nothing done");
    Check(DcSectionStartRules::PlanFor(model, 2, with(anchored)).refusal.empty(),
          "the same event in the section's own part refuses nothing");
    anchored.steps = {{StepKind::Use, 77}, {StepKind::Talk, 0}, {StepKind::Door, 88}, {StepKind::Travel, 0}};
    Plan const door3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Check(door3.refusal.empty() && Has(door3.useEvents, 7), "an event ending in a door wait is done by its door");
    anchored.steps = {{StepKind::Use, 77}, {StepKind::Kill, 555}, {StepKind::Kill, 0}};
    Plan const kill3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Check(kill3.refusal.empty() && kill3.killEntries == std::vector<uint32_t>{555} && Has(kill3.useEvents, 7),
          "uses and kills complete an event; the kill step's creature is killed whatever its flags");
    anchored.steps = {{StepKind::Travel, 0}, {StepKind::Escort, 200}};
    Check(DcSectionStartRules::PlanFor(model, 3, with(anchored)).refusal.empty(),
          "an escort ended by an earlier boss is done");
    anchored.steps = {{StepKind::Travel, 0}, {StepKind::Escort, 400}};
    Check(!DcSectionStartRules::PlanFor(model, 3, with(anchored)).refusal.empty(),
          "an escort ended by a later boss is refused");
    for (StepKind kind : {StepKind::Cast, StepKind::Spawn, StepKind::Hook, StepKind::Hold})
    {
        anchored.steps = {{kind, 0}, {StepKind::Kill, 0}};
        Check(!DcSectionStartRules::PlanFor(model, 3, with(anchored)).refusal.empty(),
              "a cast, a summon wait, a hook or a sequence hold before the end is refused");
    }

    Event leads = Ev(16, true, 300, true, Pos{290.0f, 0.0f, 0.0f});  // opens the way to boss 300 (section 3)
    leads.gatesBoss = true;
    leads.steps = {{StepKind::Kill, 0}, {StepKind::Hook, 0}};
    Plan const leads4 = DcSectionStartRules::PlanFor(model, 4, with(leads));
    Check(leads4.refusal.empty() && Has(leads4.conditionalDone, 16),
          "a conditional event opening the way to an earlier boss is done by that boss's death");
    Check(DcSectionStartRules::PlanFor(model, 3, with(leads)).refusal.empty(),
          "the event leading to the section's own boss is left to the run");
    leads.gatesBoss = false;  // follows boss 300 instead
    Check(!DcSectionStartRules::PlanFor(model, 4, with(leads)).refusal.empty(),
          "a conditional event following an earlier boss and ending in a hook is refused");
    leads.repeatable = true;
    Plan const again4 = DcSectionStartRules::PlanFor(model, 4, with(leads));
    Check(again4.refusal.empty() && !Has(again4.events, 16),
          "a repeatable conditional event is never done for good and is left out");

    // The settle.
    Check(DcSectionStartRules::Settled(one, 0, 0), "k = 1 starts at once");
    Check(!DcSectionStartRules::Settled(two, 5000, 5000), "a party waits while the quiet is short");
    Check(DcSectionStartRules::Settled(two, 20000, DcSectionStartRules::kQuietMs), "quiet long enough: start");
    Check(DcSectionStartRules::Settled(two, DcSectionStartRules::kSettleMaxMs, 0), "the cap ends every settle");

    std::cout << "dc-section-start-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
