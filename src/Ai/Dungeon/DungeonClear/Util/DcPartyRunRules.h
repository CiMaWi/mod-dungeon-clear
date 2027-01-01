/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCPARTYRUNRULES_H
#define _PLAYERBOT_DCPARTYRUNRULES_H

// What the driver does with the run of a dungeon purpose's party (dungeons WD6b, groups-3 GC14): it starts a party of
// bots once all are in, a party with a person at that person's word or own step, and holds the run while the person
// says to wait or goes first (GC15). Game-free; the glue is DungeonClearModule.cpp's once-a-second pass. Pinned by
// tests/dc-party-run-rules-selftest.cpp.
namespace DcPartyRunRules
{
    // Which parties a start without an owner may take. byPurpose: the purpose's own start or resume, not a console
    // verb, which never starts a run beside a player
    inline bool Accepts(bool byPurpose, bool allBots, bool personsDungeon)
    {
        return allBots || (byPurpose && personsDungeon);
    }

    // The purpose as published, the person's half from DungeonCompanyRules::Facts
    struct Party
    {
        bool allIn = false;       // ALL_IN_STEP: the first start is due
        bool started = false;     // RUN_STEP
        bool withPerson = false;
        bool mayStart = false;
        bool held = false;
        bool personFirst = false;  // the person goes first: the driver does not lead
    };

    enum class Step
    {
        None,
        Start,
        Hold,  // the running run pauses, or stays paused, without an end
        Go     // no hold of the person's is on the run, and it does not go first
    };

    inline Step StepOf(Party const& party)
    {
        // A hold ends with the person that said it: the bots it left behind go on
        if (party.started)
            return party.withPerson && (party.held || party.personFirst) ? Step::Hold : Step::Go;
        if (!party.allIn)
            return Step::None;
        if (!party.withPerson)
            return Step::Start;

        return party.mayStart && !party.held && !party.personFirst ? Step::Start : Step::None;
    }

    // The run is held by the person's word (DcRunState::held), or by "wait here" said to the leader itself, which
    // holds in every group. The two stay apart: the party's look rewrites the first every second
    inline bool Held(bool held, bool leaderWaits) { return held || leaderWaits; }

    // Whose pause it is. A run that stands for several reasons keeps the first one's, and each lifts only its own
    enum class Pause
    {
        None,
        Stop,   // the server stops (DcRunState::drain)
        Person  // the person said to wait or goes first (DcRunState::held)
    };

    // The pause due where the run would begin a pull, an event or the next point
    inline Pause PauseDue(bool enabled, bool paused, bool drain, bool held)
    {
        if (!enabled || paused)
            return Pause::None;

        return drain ? Pause::Stop : held ? Pause::Person : Pause::None;
    }

    // byPerson: the pause is the person's
    inline bool GoesOn(bool enabled, bool paused, bool held, bool byPerson)
    {
        return enabled && paused && byPerson && !held;
    }
}

#endif  // _PLAYERBOT_DCPARTYRUNRULES_H
