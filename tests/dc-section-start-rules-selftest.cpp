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

    // Scripted steps: an event is done by its end state where the fixture can set it (kills, doors, uses), else by
    // driving its steps (WD32): the run's own step performer with the leader, the party teleported where the run
    // walks, kills by the leader's hand, waves by the drive's sweep. Only an escort ended by a later boss is refused.
    using DcSectionStartRules::Drive;
    using DcSectionStartRules::DriveAction;
    using DcSectionStartRules::DriveStep;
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
    auto const driveOf = [](Plan const& plan, uint32_t id) -> Drive const*
    {
        for (Drive const& d : plan.drives)
            if (d.event == id)
                return &d;
        return nullptr;
    };
    auto const actions = [](std::vector<DriveStep> const& steps)
    {
        std::string out;
        for (DriveStep const& s : steps)
            out += "TKCP"[static_cast<int>(s.action)];
        return out;
    };
    Event anchored = events[3];  // event 7, the anchor of section 2
    anchored.name = "anchored";
    anchored.steps = {{StepKind::Travel, 0, true}, {StepKind::Talk, 0}, {StepKind::Kill, 555}};
    Plan const talk3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Check(talk3.refusal.empty() && driveOf(talk3, 7) && Has(talk3.events, 7),
          "an earlier event ending after a talk is no longer refused: it is driven");
    Check(talk3.killEntries.empty() && talk3.useEvents.empty(),
          "a driven event's kill step is not swept ahead (its creature dies at its step) and its uses are the drive's");
    Check(DcSectionStartRules::PlanFor(model, 2, with(anchored)).drives.empty(),
          "the same event in the section's own part is left to the run");
    anchored.steps = {{StepKind::Use, 77}, {StepKind::Talk, 0}, {StepKind::Door, 88}, {StepKind::Travel, 0}};
    Plan const door3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Check(door3.refusal.empty() && Has(door3.useEvents, 7) && door3.drives.empty(),
          "an event ending in a door wait is still done by its door, not driven");
    anchored.steps = {{StepKind::Use, 77}, {StepKind::Kill, 555}, {StepKind::Kill, 0}};
    Plan const kill3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Check(kill3.refusal.empty() && kill3.killEntries == std::vector<uint32_t>{555} && Has(kill3.useEvents, 7) &&
              kill3.drives.empty(),
          "uses and kills complete an event; the kill step's creature is killed whatever its flags");
    anchored.steps = {{StepKind::Travel, 0}, {StepKind::Escort, 200}};
    Check(DcSectionStartRules::PlanFor(model, 3, with(anchored)).refusal.empty(),
          "an escort ended by an earlier boss is done");
    anchored.steps = {{StepKind::Travel, 0}, {StepKind::Talk, 0}, {StepKind::Escort, 400}};
    Plan const escort3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Check(escort3.refusal.find("an escort") != std::string::npos && Empty(escort3) && escort3.drives.empty(),
          "an escort ended by a later boss stays refused, saying why, whatever else the event holds");
    for (StepKind kind : {StepKind::Cast, StepKind::Spawn, StepKind::Hook, StepKind::Hold})
    {
        anchored.steps = {{kind, 0}, {StepKind::Kill, 0}};
        Plan const one3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
        Check(one3.refusal.empty() && driveOf(one3, 7) && !Has(one3.useEvents, 7),
              "a cast, a summon wait, a hook or a sequence hold before the end is driven");
    }

    // The four kinds WD32's inventory found, modelled (not their dungeons' ids).
    // A garrison sequence: a guard, an object that starts it, a hold on the waves, two kills, two talks with a wait
    // between, the last kill.
    anchored.steps = {{StepKind::Kill, 501}, {StepKind::Use, 77}, {StepKind::Hold, 0, true}};
    anchored.steps.insert(anchored.steps.end(), {{StepKind::Kill, 502}, {StepKind::Kill, 503}, {StepKind::Talk, 0}});
    anchored.steps.insert(anchored.steps.end(), {{StepKind::Travel, 0}, {StepKind::Talk, 0}, {StepKind::Kill, 505}});
    Plan const garrison3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Drive const* garrison = driveOf(garrison3, 7);
    Check(garrison3.refusal.empty() && garrison && actions(garrison->steps) == "KPTPKKPPPK",
          "a garrison sequence ending in a hold's wave fights is driven step by step (got " +
              (garrison ? actions(garrison->steps) : std::string("none")) + ")");
    Check(garrison && garrison->steps.front().entry == 501 && garrison->steps.back().entry == 505 &&
              garrison->steps.back().step == 8,
          "a drive keeps each step's index and its kill's creature");
    Check(garrison3.killEntries.empty(), "no creature of a driven event dies before its step");
    // An arena: the spot, the hook that starts it, the hold until the gauntlet is done.
    anchored.steps = {{StepKind::Travel, 0, true}, {StepKind::Hook, 0}, {StepKind::Hold, 0, true}};
    Plan const arena3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Drive const* arena = driveOf(arena3, 7);
    Check(arena && actions(arena->steps) == "TPTP", "an event whose last step is a hold is driven to the hold's end");
    // A keg chain: the spot, the hook that uses the objects.
    anchored.steps = {{StepKind::Travel, 0, true}, {StepKind::Hook, 0}};
    Plan const kegs3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Drive const* kegs = driveOf(kegs3, 7);
    Check(kegs && actions(kegs->steps) == "TP", "a hook after a move is driven: teleport, then the hook");
    // A chamber: a conditional event opening the way to an earlier boss, its clear and the hook that confirms it.
    Event leads = Ev(16, true, 300, true, Pos{290.0f, 0.0f, 0.0f});  // opens the way to boss 300 (section 3)
    leads.gatesBoss = true;
    leads.steps = {{StepKind::Kill, 0}, {StepKind::Hook, 0}};
    Plan const leads4 = DcSectionStartRules::PlanFor(model, 4, with(leads));
    Drive const* chamber = driveOf(leads4, 16);
    Check(leads4.refusal.empty() && Has(leads4.conditionalDone, 16) && chamber && actions(chamber->steps) == "CP",
          "a conditional event opening the way to an earlier boss and ending in a hook is driven: clear, then hook");
    Check(DcSectionStartRules::PlanFor(model, 3, with(leads)).drives.empty(),
          "the event leading to the section's own boss is left to the run");
    leads.steps = {{StepKind::Kill, 0}, {StepKind::Travel, 0, true}, {StepKind::Use, 77}, {StepKind::Door, 88}};
    Plan const seal4 = DcSectionStartRules::PlanFor(model, 4, with(leads));
    Check(seal4.refusal.empty() && Has(seal4.conditionalDone, 16) && seal4.drives.empty(),
          "a conditional event opening the way to an earlier boss with no hook or hold is done by that boss's death");
    leads.steps = {{StepKind::Kill, 0}, {StepKind::Hook, 0}};
    leads.gatesBoss = false;  // follows boss 300 instead
    Plan const follows4 = DcSectionStartRules::PlanFor(model, 4, with(leads));
    Check(follows4.refusal.empty() && driveOf(follows4, 16),
          "a conditional event following an earlier boss and ending in a hook is driven");
    leads.repeatable = true;
    Plan const again4 = DcSectionStartRules::PlanFor(model, 4, with(leads));
    Check(again4.refusal.empty() && !Has(again4.events, 16) && again4.drives.empty(),
          "a repeatable conditional event is never done for good and is left out");

    // Order: drives follow `events` (the anchored ones in section order, then the conditional ones).
    leads.repeatable = false;
    anchored.steps = {{StepKind::Travel, 0, true}, {StepKind::Hook, 0}};
    std::vector<Event> both = with(anchored);
    both.push_back(leads);
    Plan const both4 = DcSectionStartRules::PlanFor(model, 4, both);
    Check(both4.drives.size() == 2 && both4.drives[0].event == 7 && both4.drives[1].event == 16,
          "an anchored drive runs before a conditional one, as the events are listed");

    // Clear order (WD32-ii): a driven anchored event comes before the bosses ordered after its anchor (a keg chain
    // before the boss it wakes), so those earlier bosses are spared by the first sweep and die after that drive; a
    // boss ordered before the anchor dies in the first sweep. A drive's named kill is spared until its own drive.
    Drive const* kegsOrder = driveOf(kegs3, 7);
    Check(kegsOrder && kegsOrder->after == (std::vector<uint32_t>{200, 201}),
          "the bosses ordered after a driven anchor die after its drive");
    Check(!DcSectionStartRules::Spared(kegs3, 0, 100, false),
          "a boss ordered before the driven anchor dies in the first sweep");
    Check(DcSectionStartRules::Spared(kegs3, 0, 200, false) && DcSectionStartRules::Spared(kegs3, 0, 201, false),
          "a boss ordered after the driven anchor is spared while its drive has not run");
    Check(!DcSectionStartRules::Spared(kegs3, 1, 200, false), "after the drive the boss is the sweep's again");
    Plan const kegs4 = DcSectionStartRules::PlanFor(model, 4, with(anchored));
    Drive const* kegsFour = driveOf(kegs4, 7);
    Check(kegsFour && kegsFour->after == (std::vector<uint32_t>{200, 201, 300}),
          "every earlier boss ordered after the anchor waits for the drive, in roster order");
    Plan const twoDrives4 = DcSectionStartRules::PlanFor(model, 4, both);
    Check(twoDrives4.drives.size() == 2 && twoDrives4.drives[0].after == (std::vector<uint32_t>{200, 201, 300}) &&
              twoDrives4.drives[1].after.empty(),
          "a conditional drive has no anchor and holds no boss back");
    Check(DcSectionStartRules::Spared(garrison3, 0, 501, false) &&
              DcSectionStartRules::Spared(garrison3, 0, 505, false) &&
              !DcSectionStartRules::Spared(garrison3, 1, 505, false),
          "a drive's named kill is spared by the sweep until its drive has run");
    Check(!DcSectionStartRules::Spared(kegs3, 0, 200, true), "a held boss that fights dies as the party would kill it");
    Check(DcSectionStartRules::Spared(garrison3, 0, 501, true),
          "a drive's named kill waits for its step even in a fight");
    Check(!DcSectionStartRules::Spared(kill3, 0, 555, false) && !DcSectionStartRules::Spared(kill3, 0, 200, false),
          "an event done by its end state spares nothing");

    // A door wait after a hook (WD32-ii): the script's state is more than the door, so the event is driven; a talk, a
    // cast, a use or a kill before the door keeps the door rule (the door is that end).
    anchored.steps = {{StepKind::Travel, 0, true}, {StepKind::Hook, 0}, {StepKind::Door, 88}};
    Plan const hookDoor3 = DcSectionStartRules::PlanFor(model, 3, with(anchored));
    Drive const* hookDoor = driveOf(hookDoor3, 7);
    Check(hookDoor && actions(hookDoor->steps) == "TPP", "a hook before the final door wait makes the event driven");
    anchored.steps = {{StepKind::Hold, 0, true}, {StepKind::Door, 88}};
    Check(driveOf(DcSectionStartRules::PlanFor(model, 3, with(anchored)), 7) != nullptr,
          "a hold before the final door wait makes the event driven");
    for (StepKind kind : {StepKind::Talk, StepKind::Cast, StepKind::Use, StepKind::Kill})
    {
        anchored.steps = {{kind, 77}, {StepKind::Door, 88}};
        Check(DcSectionStartRules::PlanFor(model, 3, with(anchored)).drives.empty(),
              "a talk, a cast, a use or a kill before the final door wait keeps the door rule");
    }

    // The drive's sweep and its step clock.
    float const reach = DcSectionStartRules::kDriveReach;
    Check(DcSectionStartRules::DriveKills(true, true, reach), "a hostile summon within reach dies while driving");
    Check(!DcSectionStartRules::DriveKills(true, true, reach + 1.0f), "a summon beyond reach is left");
    Check(!DcSectionStartRules::DriveKills(false, true, 1.0f), "a spawned creature is the sections' sweep's");
    Check(!DcSectionStartRules::DriveKills(true, false, 1.0f), "a friendly summon (a crew, an escort) is left");
    Check(!DcSectionStartRules::DriveStepTimedOut(59999, 60000) && DcSectionStartRules::DriveStepTimedOut(60000, 60000),
          "a drive step ends at its own timeout");
    Check(DcSectionStartRules::DriveStepTimedOut(DcSectionStartRules::kDriveStepMaxMs, 0) &&
              !DcSectionStartRules::DriveStepTimedOut(DcSectionStartRules::kDriveStepMaxMs - 1, 0),
          "a drive step without a timeout ends at the cap");

    // A test run of one section (pve-development WPE12): its argument, its entrance, where it starts, what it clears.
    using DcSectionStartRules::ParseSection;
    Check(ParseSection("1") == 1 && ParseSection("10") == 10, "section= takes a whole number");
    for (char const* bad : {"", "0", "-1", "+1", "2x", "1.5", " 3", "9999"})
        Check(ParseSection(bad) == 0, "section= refuses anything else");
    using DcSectionRules::Pos;
    std::optional<Pos> const nowhere;
    std::optional<Pos> const given = Pos{1.0f, 0.0f, 0.0f};
    std::optional<Pos> const listed = Pos{2.0f, 0.0f, 0.0f};
    std::optional<Pos> const trigger = Pos{3.0f, 0.0f, 0.0f};
    Check(DcSectionStartRules::ArrivalOf(given, listed, trigger)->x == 1.0f, "the run's own entrance comes first");
    Check(DcSectionStartRules::ArrivalOf(nowhere, listed, trigger)->x == 2.0f, "then the catalogue's");
    Check(DcSectionStartRules::ArrivalOf(nowhere, nowhere, trigger)->x == 3.0f, "then the map's entrance trigger");
    Check(!DcSectionStartRules::ArrivalOf(nowhere, nowhere, nowhere), "no entrance is no place, not the map's origin");
    auto const refusing = [](std::vector<uint32_t> const& refused)
    { return [refused](uint32_t k) { return std::string(Has(refused, k) ? "summoned" : ""); }; };
    Check(DcSectionStartRules::StartFor(4, refusing({})) == 4, "a section that can be started starts there");
    Check(DcSectionStartRules::StartFor(4, refusing({4})) == 3, "a refused one from the last before it that can");
    Check(DcSectionStartRules::StartFor(4, refusing({3, 4})) == 2, "past every refused one");
    Check(DcSectionStartRules::StartFor(3, refusing({1, 2, 3})) == 1, "at worst from the entrance");
    uint32_t const sections = static_cast<uint32_t>(model.sections.size());
    std::vector<uint32_t> whole = DcSectionStartRules::EntriesOf(model, 1, sections);
    std::vector<uint32_t> joined;
    for (uint32_t k = 1; k <= sections; ++k)
    {
        std::vector<uint32_t> const own = DcSectionStartRules::EntriesOf(model, k, k);
        Plan const start = DcSectionStartRules::PlanFor(model, k, {});
        for (DcSectionRules::Point const& boss : model.sections[k - 1].bosses)
            Check(Has(own, boss.entry), "a section's run clears its boss");
        for (uint32_t const entry : own)
            Check(!Has(start.latches, entry), "nothing a section's run clears is marked passed at its start");
        joined.insert(joined.end(), own.begin(), own.end());
    }
    Check(joined == whole && !whole.empty(), "the sections' runs together clear the whole roster, each entry once");
    std::vector<uint32_t> const lastTwo = DcSectionStartRules::EntriesOf(model, sections - 1, sections);
    Check(Subset(DcSectionStartRules::EntriesOf(model, sections - 1, sections - 1), lastTwo) &&
              Subset(DcSectionStartRules::EntriesOf(model, sections, sections), lastTwo),
          "a run started one section early clears both");

    // The settle.
    Check(DcSectionStartRules::Settled(one, 0, 0), "k = 1 starts at once");
    Check(!DcSectionStartRules::Settled(two, 5000, 5000), "a party waits while the quiet is short");
    Check(DcSectionStartRules::Settled(two, 20000, DcSectionStartRules::kQuietMs), "quiet long enough: start");
    Check(DcSectionStartRules::Settled(two, DcSectionStartRules::kSettleMaxMs, 0), "the cap ends every settle");

    std::cout << "dc-section-start-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
