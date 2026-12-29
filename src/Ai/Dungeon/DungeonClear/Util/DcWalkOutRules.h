/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWALKOUTRULES_H
#define _PLAYERBOT_DCWALKOUTRULES_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcExitRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"

// The party's way out after a finished run (dungeons WD25-i, WD.39): a finished all-bot party leaves as one group.
// The leader chooses the door once; the run does not end at its last boss but goes on to that door as its last leg,
// with the run's own clearing, camps, rez and wipe rules (the anchor is a travel objective at the door's route end),
// and ends `done` there. At the door every member steps out by the leader's door (DcExitRules' walk, now a few
// yards); a member that dies on its way and releases outside writes `leave released`. The group's dissolve outside
// waits until no member is inside or fighting (mod-playerbots GroupPurposeMgr::EndHeldRuns). The choices are made
// here, pinned by tests/dc-walk-out-rules-selftest.cpp (with generated orderings of a party's way out).
namespace DcWalkOutRules
{
    // The way out's anchor: a travel objective NextDungeonBossValue returns on the run's owner while the party walks
    // out. No creature has this entry; DcObjectiveArriveAction latches it into ClearedAnchors on arrival.
    inline constexpr uint32_t kAnchorEntry = 0xFFFFFF00u;
    // The anchor is the route's end in front of the door; the members' own walk covers the last yards.
    inline constexpr float kArriveYd = 10.0f;
    // Doors the leader's choice builds routes to, nearest (straight line) first: as the members' walk did.
    inline constexpr uint32_t kDoorsTried = 2;

    // The driver's routes reach no door (a spot the mesh joins badly): the doors' routes from each living member in
    // turn, until one reaches a door.
    inline bool AsksMembers(uint32_t doorSoFar) { return doorSoFar == 0; }

    struct Door
    {
        uint32_t trigger = 0;
        bool complete = false;  // the route reaches the door (ReachesDoor)
        float routeYd = 0.0f;
    };

    // A route reaches its door when it is complete, or when the navmesh ends beside the trigger: within the trigger's
    // radius plus the anchor's arrival radius of its centre (WD25-i round 2: an entrance trigger 11 yd from a party
    // risen after a wipe had a partial 3 yd route, so the party walked 860 yd to the other door). The members' walk
    // steps from the route's end into the trigger. A route that passes a shut door the party cannot open (the
    // run's door rule: a key, a script's seal) reaches nothing, whatever its end (WD25-ii: end-90's complete route to
    // the back door crossed a keyed door; the party paused there until its leg went overdue).
    inline bool ReachesDoor(bool complete, bool reachable, float endToDoorYd, float triggerRadiusYd,
                            bool shutDoorOnRoute)
    {
        if (shutDoorOnRoute)
            return false;
        return complete || (reachable && endToDoorYd <= triggerRadiusYd + kArriveYd);
    }

    // A member's last yards (WD25-iii): past its route's end (or with its route lost) beside the trigger, within the
    // trigger's radius plus the anchor's arrival radius of its centre, with no complete route, the member steps
    // straight in on its own floor (no path search), as ReachesDoor assumes (ws-229lbrs-7-r3: the mesh ended 9-12 yd
    // short of a trigger whose centre stands 2.6 yd above the floor; the pathed step was refused and the member stood
    // until its walk went overdue). Only when a step on its own floor ends inside the trigger (the height gap below
    // the radius): a trigger on another floor, or a box trigger (no radius), keeps the pathed step. Bounded by the
    // walk's deadline as before.
    inline bool StepsStraight(bool routeComplete, float toTriggerYd, float heightGapYd, float triggerRadiusYd)
    {
        if (routeComplete || triggerRadiusYd <= 0.0f)
            return false;
        if (heightGapYd < 0.0f)
            heightGapYd = -heightGapYd;
        return heightGapYd < triggerRadiusYd && toTriggerYd <= triggerRadiusYd + kArriveYd;
    }

    // A shut door lies on the route when it stands within this many yards (plan view) of one of its legs, on that
    // leg's floor (DC_DOOR_Z_BAND): a doorway is a few yards wide and the route runs through its middle.
    inline constexpr float kDoorOnRouteYd = 5.0f;

    // One zone line (an area trigger that teleports off the map) of the run's map.
    struct ZoneLine
    {
        bool nearArrival = false;   // within DcZoneLine's ExitNearArrival of where a teleport onto this map lands
        bool intoInstance = false;  // its teleport lands in another dungeon or raid, not in the open world
    };

    // The run's doors among its map's zone lines (DcZoneLine::ExitsOf, read by the party's door and each member's
    // own walk): the lines that lead out into the open world, and of those the ones beside an arrival (an entrance's
    // two triggers lie together; a jump-down exit far from every arrival is no door to walk to). A line into another
    // instance is never a door (WD25-ii: 229's trigger into a raid lies beside the arrival from that raid, and the
    // party walked 860-2331 yd through closed doors to it). No line leads out: the old choice among all of them, so
    // no map loses its doors.
    inline std::vector<size_t> DoorsOf(std::vector<ZoneLine> const& lines)
    {
        std::vector<size_t> out;
        for (size_t i = 0; i < lines.size(); ++i)
            if (!lines[i].intoInstance)
                out.push_back(i);
        if (out.empty())
            for (size_t i = 0; i < lines.size(); ++i)
                out.push_back(i);
        std::vector<size_t> doors;
        for (size_t const i : out)
            if (lines[i].nearArrival)
                doors.push_back(i);
        return doors.empty() ? out : doors;
    }

    // The leader's one choice: the shortest complete route among the doors tried. None complete: 0, the party has no
    // way out of its own (each member leaves as before: DcExitRules).
    inline uint32_t ChooseDoor(std::vector<Door> const& doors)
    {
        uint32_t best = 0;
        float bestYd = 0.0f;
        for (Door const& d : doors)
            if (d.complete && d.trigger && (!best || d.routeYd < bestYd))
            {
                best = d.trigger;
                bestYd = d.routeYd;
            }
        return best;
    }

    // The run's way out, on the owner's run state (DcRunState::wayOut); Reset with the run.
    enum class Stage : uint8_t
    {
        NotStarted,
        Walking,  // the anchor is the run's target
        Ended,    // reached, or overdue: the run ends at its next all-cleared tick
    };

    // How the run whose way out this is ended: its roster cleared, at a wipe (*After a wipe*, below) or short of
    // members.
    enum class LegEnd : uint8_t
    {
        Done,
        WipedOut,
        Stuck,  // no boss left that the raid had not given up (DcWipeRules, *A raid's tries*)
        ShortHanded,  // a member is not coming back and too few are left (DcWipeRules::Answer::Leave)
    };

    struct Leg
    {
        Stage stage = Stage::NotStarted;
        LegEnd end = LegEnd::Done;
        uint32_t door = 0;  // the exit trigger
        float x = 0.0f;     // the anchor: the route's end
        float y = 0.0f;
        float z = 0.0f;
        float routeYd = 0.0f;
        uint32_t sinceMs = 0;
        uint32_t budgetMs = 0;
    };

    // The leg's bound: every wait ends. Wider than a walk's (DcExitRules::WalkDeadlineMs) because the party clears
    // what stands on the way: a base for fights and a rest, plus a second per yard. Past it the run ends where the
    // party stands and each member leaves on its own (the old way, the stone first on a long walk).
    inline constexpr uint32_t kLegBaseMs = 300000;
    inline constexpr uint32_t kLegMsPerYd = 1000;

    inline uint32_t LegBudgetMs(float routeYd)
    {
        if (routeYd < 0.0f)
            routeYd = 0.0f;
        if (routeYd > 5000.0f)
            routeYd = 5000.0f;
        return kLegBaseMs + static_cast<uint32_t>(routeYd) * kLegMsPerYd;
    }

    // Who decides when the party leaves after its run: the bots of a party without a player, or the player (groups-3
    // GC18). With a player the run ends where the party stands; its purpose says when the bots walk out
    // (DungeonCompanyRules::AtEnd), and DcRunStop::WalkOut hands them the way.
    enum class Decides : uint8_t
    {
        Bots,
        Person,
    };

    // What the all-cleared tick does (DungeonClearDisableOnClearedAction). door: ChooseDoor's answer, asked only when
    // AsksDoor says so (two path builds, once).
    enum class AtAllCleared : uint8_t
    {
        StartWayOut,
        Wait,            // the party is on its way out: the run does not end
        StayWithPerson,  // the run ends, and nobody leaves
        End,
    };

    inline bool AsksDoor(Stage stage, Decides decides)
    {
        return stage == Stage::NotStarted && decides == Decides::Bots;
    }

    inline AtAllCleared OnAllCleared(Stage stage, Decides decides, uint32_t door)
    {
        if (stage == Stage::Walking)
            return AtAllCleared::Wait;
        if (stage == Stage::NotStarted && decides == Decides::Person)
            return AtAllCleared::StayWithPerson;
        if (stage == Stage::NotStarted && door)
            return AtAllCleared::StartWayOut;
        return AtAllCleared::End;
    }

    // The owner's next target while walking (NextDungeonBossValue): the anchor until it is latched or the bound
    // passes.
    enum class Target : uint8_t
    {
        None,  // not walking: the roster decides
        Anchor,
        Reached,
        Overdue,
    };

    inline Target OnNextTarget(Stage stage, bool anchorLatched, uint32_t elapsedMs, uint32_t budgetMs)
    {
        if (stage != Stage::Walking)
            return Target::None;
        if (anchorLatched)
            return Target::Reached;
        if (elapsedMs > budgetMs)
            return Target::Overdue;
        return Target::Anchor;
    }

    // === After a wipe that ends the run (WD.39; WD25-i round 2) ===
    // A run that ends at a wipe (a second wipe at one place, or members still missing past the regroup's deadline)
    // leaves together too: the party regroups in the wipe hold as before a retry (every member risen inside and
    // rested), then goes to the leader's door as the run's last leg; the run's `end wiped_out` row is written at the
    // door. Bound: a wipe while such a hold or any leg is going ends the run at once, each member on its own way.

    // The wipe's decision (DcWipeRules::OnWipe said `ends`). `holdEndsRun`: the hold that is going already ends the
    // run. allBots: no player in the party (a player decides when to leave).
    enum class AtWipe : uint8_t
    {
        Retry,          // the hold, then the retry (unchanged)
        HoldThenLeave,  // the hold, then the way out
        EndNow,         // the run ends here; each member leaves on its own (DcExitRules)
    };

    inline AtWipe OnWipeDecided(bool ends, bool holdEndsRun, Stage stage, bool allBots)
    {
        if (holdEndsRun)
            return AtWipe::EndNow;  // any wipe while the party regroups to leave
        if (!ends)
            return AtWipe::Retry;
        if (stage != Stage::NotStarted || !allBots)
            return AtWipe::EndNow;
        return AtWipe::HoldThenLeave;
    }

    // The hold's step. `retryDue`: all back and rested (DcWipeRules::Hold::Retry); `missingOverdue`: members missing
    // past the regroup's deadline (Hold::End). `endsRun`: the wipe that began the hold ends the run. The door is asked
    // (two path builds, once) only when the run ends here: AsksDoorAfterHold.
    enum class AfterHold : uint8_t
    {
        Wait,
        Retry,
        LeaveTogether,  // the way out starts, LegEnd::WipedOut
        End,            // the run ends here; each member leaves on its own
    };

    inline bool RunEndsAfterHold(bool retryDue, bool missingOverdue, bool endsRun)
    {
        return missingOverdue || (retryDue && endsRun);
    }

    inline bool AsksDoorAfterHold(bool retryDue, bool missingOverdue, bool endsRun, Stage stage, bool allBots)
    {
        return RunEndsAfterHold(retryDue, missingOverdue, endsRun) &&
               AsksDoor(stage, allBots ? Decides::Bots : Decides::Person);
    }

    inline AfterHold OnHoldStep(bool retryDue, bool missingOverdue, bool endsRun, Stage stage, bool allBots,
                                uint32_t door)
    {
        if (!RunEndsAfterHold(retryDue, missingOverdue, endsRun))
            return retryDue ? AfterHold::Retry : AfterHold::Wait;
        return stage == Stage::NotStarted && allBots && door ? AfterHold::LeaveTogether : AfterHold::End;
    }

    // === The same with a person in the party (groups-3 GC17, GC.9) ===
    // No wipe ends the run or takes the party out: it regroups every time, and its purpose asks to try again or, after
    // a second wipe at one place and with members missing, whether to leave. The driver only waits for the answer.

    inline AtWipe OnWipeDecided(bool ends, bool holdEndsRun, Stage stage, DcWipeRules::Party party)
    {
        return party == DcWipeRules::Party::Person
                   ? AtWipe::Retry
                   : OnWipeDecided(ends, holdEndsRun, stage, party == DcWipeRules::Party::Bots);
    }

    inline bool AsksDoorAfterHold(bool retryDue, bool missingOverdue, bool endsRun, Stage stage,
                                  DcWipeRules::Party party)
    {
        return party != DcWipeRules::Party::Person &&
               AsksDoorAfterHold(retryDue, missingOverdue, endsRun, stage, party == DcWipeRules::Party::Bots);
    }

    // answered: no wipe waits for the person's word or own step any more (DungeonCompanyRules::Facts::again)
    inline AfterHold OnHoldStep(bool retryDue, bool missingOverdue, bool endsRun, Stage stage,
                                DcWipeRules::Party party, uint32_t door, bool answered)
    {
        if (party != DcWipeRules::Party::Person)
            return OnHoldStep(retryDue, missingOverdue, endsRun, stage, party == DcWipeRules::Party::Bots, door);
        return answered && (retryDue || missingOverdue) ? AfterHold::Retry : AfterHold::Wait;
    }

    // The roster's answer once a wiped or short-handed run's way out ended (reached or overdue): none, so the
    // all-cleared tick ends the run at the door with the leg's end (a done run's roster is empty anyway).
    inline bool RosterDone(Stage stage, LegEnd end) { return stage == Stage::Ended && end != LegEnd::Done; }

    // A member's door: the leader's choice when the run made one, else the member's own nearest (DcExitRules' walk).
    inline uint32_t MemberDoor(uint32_t runDoor, uint32_t ownNearest) { return runDoor ? runDoor : ownNearest; }

    // The leave action ticks for a living member only; a dead member keeps its way out, so the strip writes its row
    // when its ghost is released outside.
    inline bool LeaveTicks(bool hasExit, bool alive) { return hasExit && alive; }

    // The strip's `leave` row once the member is off the run's map: its way when alive, `leave released` when it
    // died on the way and its ghost was released outside. Alive with no way of its own: none.
    inline char const* LeaveRowWord(DcExitRules::Way way, bool alive)
    {
        return alive ? DcExitRules::LeaveWord(way) : "leave released";
    }
}

#endif
