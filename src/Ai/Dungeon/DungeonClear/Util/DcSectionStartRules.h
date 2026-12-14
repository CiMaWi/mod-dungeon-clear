/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSECTIONSTARTRULES_H
#define _PLAYERBOT_DCSECTIONSTARTRULES_H

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "DcSectionRules.h"

// The section fixture's decisions (dungeons WD30), game-free: what a party started at section k of its instance finds
// done, as a party that had cleared sections 1..k-1 would have left it. The console verb `dc section <bot> <k>`
// (Util/DcSectionStart.cpp) applies the plan in the game. Pinned by tests/dc-section-start-rules-selftest.cpp.
//
// Rules:
// - Before section k lie sections 1..k-1: their bosses (killed by the fixture, whatever their flags), their objective
//   anchors (latched as passed), the scripted events of those anchors, and the conditional events of those sections.
//   A conditional event's section is that of the boss its author tied it to (the boss it follows, or the boss it
//   opens the way to): a place alone misleads where floors overlap (a door below the next floor's boss is nearer to
//   that boss than to the one it follows). An event tied to no boss of the sections lies where its last step with a
//   place lies; one without a place has no section and is never done for the party.
//   Section k and later are never touched: k = 1 does nothing.
// - The kill bits credited are those of the earlier sections' credited bosses, each bit once (bosses sharing a bit end
//   one section). A section without a kill bit (row=none) is done by its boss's death alone.
// - A creature belongs to an earlier section when its place (its spawn point, a summon's home) lies in one
//   (DcSectionRules::Model::SectionOfSpawn); no sections means none.
// - A scripted event before k is completed by its end state, which the fixture reproduces only for some steps:
//   travel and waits (the party starts past them), kills (the sweep; a kill step's creature dies whatever its flags),
//   doors (set to the state the event waits for) and object uses (the fixture uses the object as the leader would).
//   An event whose last step other than travel is a door wait is complete with that door, whatever came before it (a
//   talk or a cast that opens it). Otherwise a talk, a cast or item use, a wait for a summon, a scripted hook or a
//   hold on a scripted sequence leaves a state the fixture cannot set: the start is refused, naming the event. An
//   escort is complete when the creature that ends it is an earlier boss. A conditional event its author placed
//   before a boss (PanelBeforeBoss) is over, in a clear, before that boss dies: with that boss among the earlier ones
//   it is taken as done, its kills made by the sweep. Its predicate still reads live state, so a state the sweep did
//   not reproduce fires it again; the run then logs it as a `run-event` of an earlier section. A repeatable
//   conditional event is never done for good (its predicate fires it again when due) and is left out.
// - A refused k plans nothing, and every refusal names its reason.
// - The party starts once no creature of an earlier section died for kQuietMs (a death can start a timed sequence
//   that summons more), the fixture sweeping every kSweepEveryMs, and at the latest after kSettleMaxMs; k = 1 starts
//   at once.
namespace DcSectionStartRules
{
    using DcSectionRules::Model;
    using DcSectionRules::Pos;

    inline constexpr uint32_t kSweepEveryMs = 1000;
    inline constexpr uint32_t kQuietMs = 15000;
    inline constexpr uint32_t kSettleMaxMs = 60000;

    // What an event's step leaves, as the fixture reads it.
    enum class StepKind : uint8_t
    {
        Travel,  // a move, jump, drop, teleport, wait or water breathing: the start lies past it
        Kill,    // a kill or a clear: the sweep (entry: the creature a kill step names, 0 for a clear)
        Door,    // a wait for an object's state (entry: the object)
        Use,     // an object use (entry: the object)
        Talk,    // a gossip
        Cast,    // a spell cast or an item use
        Escort,  // an escort (entry: the creature whose appearance ends it)
        Spawn,   // a wait for a creature to appear
        Hook,    // a scripted hook
        Hold,    // a move that holds until a scripted sequence reaches a value
    };

    struct Step
    {
        StepKind kind = StepKind::Travel;
        uint32_t entry = 0;
    };

    // A scripted event of the map as the fixture reads it.
    struct Event
    {
        uint32_t id = 0;
        bool conditional = false;  // fired by a predicate; else anchored to an objective (its anchor places it)
        uint32_t bossEntry = 0;    // the boss it follows or opens the way to, 0 = none
        bool hasEnd = false;       // a step with a place exists
        Pos end;                   // the place of its last step with one
        bool gatesBoss = false;    // bossEntry is the boss it opens the way to (not the one it follows)
        bool repeatable = false;   // a conditional event that may fire again
        std::string name;
        std::vector<Step> steps;
    };

    struct Plan
    {
        std::string refusal;                     // empty: the start goes
        uint32_t section = 0;                    // k
        uint32_t count = 0;                      // the map's sections
        Pos start;                               // where the party starts
        std::vector<uint32_t> bossEntries;       // the earlier sections' bosses
        uint32_t creditMask = 0;                 // the earlier sections' kill bits
        std::vector<uint32_t> latches;           // roster entries to mark passed: earlier bosses and anchors
        std::vector<uint32_t> events;            // events done: the earlier anchors' events, then conditional ones
        std::vector<uint32_t> conditionalDone;   // the conditional ones among them (latched by their key)
        std::vector<uint32_t> killEntries;       // the kill steps' creatures of the events done: die whatever flags
        std::vector<uint32_t> useEvents;         // the anchored events done whose object uses the fixture makes
    };

    // True when `at` lies in a section before k.
    inline bool Before(Model const& model, uint32_t k, Pos const& at)
    {
        uint32_t const section = model.SectionOfSpawn(at.x, at.y, at.z);
        return section >= 1 && section < k;
    }

    // The section of the boss `entry`, 0 when no section holds it.
    inline uint32_t SectionOfBossEntry(Model const& model, uint32_t entry)
    {
        for (DcSectionRules::Section const& s : model.sections)
            for (DcSectionRules::Point const& boss : s.bosses)
                if (entry && boss.entry == entry)
                    return s.number;
        return 0;
    }

    // The section of an event, 0 = none.
    inline uint32_t SectionOfEvent(Model const& model, Event const& event)
    {
        if (uint32_t const section = SectionOfBossEntry(model, event.bossEntry))
            return section;
        return event.hasEnd ? model.SectionOfSpawn(event.end.x, event.end.y, event.end.z) : 0;
    }

    inline bool Holds(std::vector<uint32_t> const& list, uint32_t value)
    {
        return std::find(list.begin(), list.end(), value) != list.end();
    }

    // Why the fixture cannot leave `event` as its end leaves it with `bossesBefore` dead; empty when it can.
    inline std::string Unfinishable(Event const& event, std::vector<uint32_t> const& bossesBefore)
    {
        if (event.conditional && event.gatesBoss && Holds(bossesBefore, event.bossEntry))
            return "";
        Step const* last = nullptr;
        for (Step const& step : event.steps)
            if (step.kind != StepKind::Travel)
                last = &step;
        if (!last || last->kind == StepKind::Door)
            return "";
        for (Step const& step : event.steps)
            switch (step.kind)
            {
                case StepKind::Talk:
                    return "a talk";
                case StepKind::Cast:
                    return "a cast or item use";
                case StepKind::Spawn:
                    return "a wait for a summon";
                case StepKind::Hook:
                    return "a scripted hook";
                case StepKind::Hold:
                    return "a hold on a scripted sequence";
                case StepKind::Escort:
                    if (!Holds(bossesBefore, step.entry))
                        return "an escort";
                    break;
                default:
                    break;
            }
        return "";
    }

    inline Plan PlanFor(Model const& model, uint32_t k, std::vector<Event> const& events)
    {
        Plan plan;
        plan.section = k;
        plan.count = static_cast<uint32_t>(model.sections.size());
        if (model.sections.empty())
        {
            plan.refusal = "the map has no sections";
            return plan;
        }
        if (k < 1 || k > plan.count)
        {
            plan.refusal = "section " + std::to_string(k) + " is not in 1.." + std::to_string(plan.count);
            return plan;
        }

        DcSectionRules::Section const& section = model.sections[k - 1];
        plan.start = section.start;
        plan.bossEntries = section.bossesBefore;
        plan.latches = section.bossesBefore;
        plan.latches.insert(plan.latches.end(), section.latchesBefore.begin(), section.latchesBefore.end());
        plan.events = section.eventsBefore;
        for (uint32_t i = 0; i + 1 < k; ++i)
            for (DcSectionRules::Point const& boss : model.sections[i].bosses)
                if (boss.credited && boss.encounterIndex < 32)
                    plan.creditMask |= 1u << boss.encounterIndex;
        for (Event const& event : events)
        {
            uint32_t const at = event.conditional && !event.repeatable ? SectionOfEvent(model, event) : 0;
            if (!at || at >= k)
                continue;
            if (!Holds(plan.events, event.id))
                plan.events.push_back(event.id);
            plan.conditionalDone.push_back(event.id);
        }
        for (uint32_t const id : plan.events)
            for (Event const& event : events)
            {
                if (event.id != id || event.conditional != Holds(plan.conditionalDone, id))
                    continue;
                std::string const why = Unfinishable(event, plan.bossEntries);
                if (!why.empty())
                {
                    Plan refused;
                    refused.section = k;
                    refused.count = plan.count;
                    refused.refusal = "event " + std::to_string(id) + " '" + event.name + "' before section " +
                                      std::to_string(k) + " ends in " + why + ", a state the fixture cannot set";
                    return refused;
                }
                for (Step const& step : event.steps)
                    if (step.kind == StepKind::Kill && step.entry && !Holds(plan.killEntries, step.entry))
                        plan.killEntries.push_back(step.entry);
                if (!event.conditional)
                    plan.useEvents.push_back(id);
            }
        return plan;
    }

    // The party may start: `elapsedMs` since the fixture began, `quietMs` since its last kill.
    inline bool Settled(Plan const& plan, uint32_t elapsedMs, uint32_t quietMs)
    {
        return plan.section <= 1 || quietMs >= kQuietMs || elapsedMs >= kSettleMaxMs;
    }

    // The bits of a mask, counted (the bosses credited).
    inline uint32_t Bits(uint32_t mask)
    {
        uint32_t n = 0;
        for (; mask; mask &= mask - 1)
            ++n;
        return n;
    }
}

#endif  // _PLAYERBOT_DCSECTIONSTARTRULES_H
