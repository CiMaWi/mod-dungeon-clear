/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSECTIONSTARTRULES_H
#define _PLAYERBOT_DCSECTIONSTARTRULES_H

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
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
//   hold on a scripted sequence leaves a state only the script's own code makes, so the fixture drives the event
//   (WD32, Driven/DriveFor): after the sweep, the uses and the kill bits it runs the event's steps in order with the
//   leader, as the run would, through the run's own step performer (the script's handlers do the rest); the party is
//   teleported where the run walks, a named kill dies by the leader's hand at its step (never ahead), a clear kills
//   around its place, and summons the script sends at the party die while the drive runs (DriveKills). Each step
//   ends at its own gate or its timeout (DriveStepTimedOut); a step that times out stops the fixture, naming the
//   event and the step. A driven anchored event starts with the party at its anchor (where the run starts it); an
//   earlier boss ordered after a driven anchor (a keg chain before the boss it wakes, a talk before the boss it turns
//   hostile) is spared by the sweep until that drive has run, unless it fights (HoldBackBosses, Spared); a drive's
//   named kill is the leader's (WD30's kill rule KillSelf leaves no corpse loot, which a later step of the same event
//   can need). An event ending in a door wait after a hook or a hold is driven too (the script's state is more than
//   the door). An escort is complete when the creature that ends it is an earlier boss; one ended by a
//   later boss is the only refusal left. A conditional event its author placed before a boss (PanelBeforeBoss) is
//   over, in a clear, before that boss dies: with that boss among the earlier ones it is taken as done, its kills
//   made by the sweep, unless it holds a hook or a hold, which is driven (the hook confirms what the deaths left).
//   Its predicate still reads live state, so a state the sweep did not reproduce fires it again; the run then logs
//   it as a `run-event` of an earlier section. A repeatable conditional event is never done for good (its predicate
//   fires it again when due) and is left out.
// - A refused k plans nothing, and every refusal names its reason.
// - The party starts once no creature of an earlier section died for kQuietMs (a death can start a timed sequence
//   that summons more), the fixture sweeping every kSweepEveryMs, and at the latest after kSettleMaxMs; k = 1 starts
//   at once.
// - A test run of section k (`dc test start ... section=k`, pve-development WPE12) starts at k, or, where k cannot be
//   started directly, at the last section before it that can (StartFor); its scope is the sections from there to k
//   (EntriesOf), and it ends when all of them are cleared.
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
        bool placed = false;  // the step names a place (a move, a hold's spot, a jump's landing)
    };

    // What the fixture does for one step of a driven event, in the step's order.
    enum class DriveAction : uint8_t
    {
        Teleport,  // the party to the step's place (the run would walk there)
        Kill,      // the step's creature dies by the leader's hand (loot and credit as a party's kill)
        Clear,     // the unfriendly creatures within the step's radius of its place die
        Perform,   // the run's own step performer with the leader, until the step reports done
    };

    struct DriveStep
    {
        DriveAction action = DriveAction::Perform;
        uint32_t step = 0;   // the index of the event's step
        uint32_t entry = 0;  // Kill: the creature
    };

    // An earlier event the fixture completes by driving its steps (dungeons WD32).
    struct Drive
    {
        uint32_t event = 0;
        std::vector<DriveStep> steps;
        std::vector<uint32_t> after;  // earlier bosses ordered after its anchor: they die once it has run
    };

    // While a drive runs, a summoned creature unfriendly to the party within this many yards of the leader dies: the
    // waves a script sends at the party, wherever their summon point lies.
    inline constexpr float kDriveReach = 100.0f;
    // A drive step without a timeout of its own ends after this long.
    inline constexpr uint32_t kDriveStepMaxMs = 120000;
    // A drive whose script asks for a restart more often than this fails (every wait ends).
    inline constexpr uint32_t kDriveRestartsMax = 3;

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
        std::vector<Drive> drives;               // the events done by driving their steps, in `events` order
    };

    // The steps of `event` as the fixture drives them, in order: a placed move teleports the party, a hold teleports
    // it to its spot and then waits on the hold's own gate, a named kill is the leader's, a clear kills around its
    // place, everything else (an object use, a door wait, a talk, a cast, a summon wait, a hook, a plain wait) is the
    // run's own step performer.
    inline std::vector<DriveStep> DriveFor(Event const& event)
    {
        std::vector<DriveStep> out;
        for (uint32_t i = 0; i < event.steps.size(); ++i)
        {
            Step const& step = event.steps[i];
            switch (step.kind)
            {
                case StepKind::Travel:
                    out.push_back({step.placed ? DriveAction::Teleport : DriveAction::Perform, i, 0});
                    break;
                case StepKind::Kill:
                    out.push_back({step.entry ? DriveAction::Kill : DriveAction::Clear, i, step.entry});
                    break;
                case StepKind::Hold:
                    if (step.placed)
                        out.push_back({DriveAction::Teleport, i, 0});
                    out.push_back({DriveAction::Perform, i, 0});
                    break;
                default:
                    out.push_back({DriveAction::Perform, i, step.entry});
                    break;
            }
        }
        return out;
    }

    // A creature the drive's sweep kills besides the earlier sections' own: a summon, unfriendly to the party, within
    // kDriveReach of the leader.
    inline bool DriveKills(bool summoned, bool unfriendly, float distance)
    {
        return summoned && unfriendly && distance <= kDriveReach;
    }

    // A drive step has run out of time: its own timeout, else kDriveStepMaxMs.
    inline bool DriveStepTimedOut(uint32_t elapsedMs, uint32_t stepTimeoutMs)
    {
        return elapsedMs >= (stepTimeoutMs ? stepTimeoutMs : kDriveStepMaxMs);
    }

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

    // Why the fixture cannot complete `event` with `bossesBefore` dead, by its end state or by a drive; empty when it
    // can. Only an escort ended by a later boss is left: the escorted creature walks with the party, which a drive
    // that teleports cannot do.
    inline std::string Unfinishable(Event const& event, std::vector<uint32_t> const& bossesBefore)
    {
        for (Step const& step : event.steps)
            if (step.kind == StepKind::Escort && !Holds(bossesBefore, step.entry))
                return "an escort the fixture cannot walk";
        return "";
    }

    // True when the fixture completes `event` by driving its steps rather than by its end state: its end holds a step
    // whose effect only the script's own code makes (a talk, a cast, a summon wait, a hook, a hold), with the last
    // step other than travel not a door wait (the door is that end). A conditional event opening the way to an
    // earlier boss is done by that boss's death unless it holds a hook or a hold (its hook confirms what the deaths
    // left: a chamber's confirmation).
    inline bool Driven(Event const& event, std::vector<uint32_t> const& bossesBefore)
    {
        bool hookOrHold = false;
        for (Step const& step : event.steps)
            hookOrHold = hookOrHold || step.kind == StepKind::Hook || step.kind == StepKind::Hold;
        if (event.conditional && event.gatesBoss && Holds(bossesBefore, event.bossEntry))
            return hookOrHold;
        Step const* last = nullptr;
        for (Step const& step : event.steps)
            if (step.kind != StepKind::Travel)
                last = &step;
        if (!last)
            return false;
        if (last->kind == StepKind::Door)
            return hookOrHold;
        for (Step const& step : event.steps)
            switch (step.kind)
            {
                case StepKind::Talk:
                case StepKind::Cast:
                case StepKind::Spawn:
                case StepKind::Hook:
                case StepKind::Hold:
                    return true;
                default:
                    break;
            }
        return false;
    }

    // Clear order: a driven anchored event comes, in a clear, before the bosses ordered after its anchor (a keg chain
    // before the boss it wakes, a talk before the boss it turns hostile), so each earlier boss ordered after a driven
    // anchor dies after the drive of the latest such anchor ordered below it (Drive::after, in roster order). A
    // conditional drive has no anchor and holds nothing back.
    inline void HoldBackBosses(Model const& model, uint32_t k, Plan& plan)
    {
        std::vector<std::pair<uint32_t, uint32_t>> anchorOrder;  // drive index, its anchor's orderKey
        for (uint32_t d = 0; d < plan.drives.size(); ++d)
            for (uint32_t i = 0; i + 1 < k; ++i)
                for (DcSectionRules::Point const& anchor : model.sections[i].anchors)
                    if (anchor.eventId && anchor.eventId == plan.drives[d].event &&
                        !Holds(plan.conditionalDone, anchor.eventId))
                        anchorOrder.emplace_back(d, anchor.orderKey);
        if (anchorOrder.empty())
            return;
        std::vector<DcSectionRules::Point> bosses;
        for (uint32_t i = 0; i + 1 < k; ++i)
            for (DcSectionRules::Point const& boss : model.sections[i].bosses)
                bosses.push_back(boss);
        std::stable_sort(bosses.begin(), bosses.end(),
                         [](DcSectionRules::Point const& a, DcSectionRules::Point const& b)
                         { return a.orderKey < b.orderKey; });
        for (DcSectionRules::Point const& boss : bosses)
        {
            int32_t chosen = -1;
            uint32_t chosenOrder = 0;
            for (auto const& [drive, order] : anchorOrder)
                if (order < boss.orderKey && (chosen < 0 || order >= chosenOrder))
                {
                    chosen = static_cast<int32_t>(drive);
                    chosenOrder = order;
                }
            if (chosen >= 0 && !Holds(plan.drives[chosen].after, boss.entry))
                plan.drives[chosen].after.push_back(boss.entry);
        }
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
                                      std::to_string(k) + " holds " + why;
                    return refused;
                }
                if (Driven(event, plan.bossEntries))
                {
                    plan.drives.push_back({id, DriveFor(event), {}});
                    continue;
                }
                for (Step const& step : event.steps)
                    if (step.kind == StepKind::Kill && step.entry && !Holds(plan.killEntries, step.entry))
                        plan.killEntries.push_back(step.entry);
                if (!event.conditional)
                    plan.useEvents.push_back(id);
            }
        HoldBackBosses(model, k, plan);
        return plan;
    }

    // True when the fixture's sweep leaves `entry` alive while `drivesDone` of the plan's drives have run: a named
    // kill of a drive still to run (it dies at its step, by the leader's hand), or an earlier boss that dies after a
    // drive still to run (Drive::after) while it is not `fighting` (one the script sent at the party, or that met it,
    // dies as the party would kill it).
    inline bool Spared(Plan const& plan, uint32_t drivesDone, uint32_t entry, bool fighting)
    {
        for (uint32_t i = drivesDone; i < plan.drives.size(); ++i)
        {
            Drive const& drive = plan.drives[i];
            if (!fighting && Holds(drive.after, entry))
                return true;
            for (DriveStep const& step : drive.steps)
                if (step.action == DriveAction::Kill && step.entry == entry)
                    return true;
        }
        return false;
    }

    // The party may start: `elapsedMs` since the fixture began, `quietMs` since its last kill.
    inline bool Settled(Plan const& plan, uint32_t elapsedMs, uint32_t quietMs)
    {
        return plan.section <= 1 || quietMs >= kQuietMs || elapsedMs >= kSettleMaxMs;
    }

    // The argument of `section=`: a whole number of 1 or more; 0 for anything else.
    inline uint32_t ParseSection(std::string const& text)
    {
        if (text.empty() || text.size() > 3 || text.find_first_not_of("0123456789") != std::string::npos)
            return 0;
        return static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 10));
    }

    // Where the map's section 1 starts: the place the caller gives (a test run's own entrance), else the dungeon
    // catalogue's, else the map's entrance trigger; none when nothing names one.
    inline std::optional<Pos> ArrivalOf(std::optional<Pos> const& given, std::optional<Pos> const& catalogue,
                                        std::optional<Pos> const& trigger)
    {
        return given ? given : catalogue ? catalogue : trigger;
    }

    // The section a run of section k starts at: k, else the last one before it that `refusalOf(section)` (empty: it
    // can be started directly) does not refuse; section 1 is the entrance and is never asked.
    template <class RefusalOf>
    uint32_t StartFor(uint32_t k, RefusalOf&& refusalOf)
    {
        uint32_t from = k;
        while (from > 1 && !refusalOf(from).empty())
            --from;
        return from;
    }

    // The roster entries of the sections first..last, bosses and anchors: what a run of them clears.
    inline std::vector<uint32_t> EntriesOf(Model const& model, uint32_t first, uint32_t last)
    {
        std::vector<uint32_t> entries;
        for (DcSectionRules::Section const& section : model.sections)
        {
            if (section.number < first || section.number > last)
                continue;
            for (DcSectionRules::Point const& boss : section.bosses)
                entries.push_back(boss.entry);
            for (DcSectionRules::Point const& anchor : section.anchors)
                entries.push_back(anchor.entry);
        }
        return entries;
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
