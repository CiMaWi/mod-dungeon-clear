/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DC_LEADER_ELECTION_H
#define _DC_LEADER_ELECTION_H

#include <cstddef>
#include <vector>

// The leader-tank election rule, apart from the group walk that feeds it, so it
// can be unit tested. DcLeaderSignal::FindLeaderTank builds the candidates.
// Beside it the wider question behind whom a bot walks (groups-3 GC15), which a
// person can answer too; DcLeaderSignal::WayLeader gathers its facts. Pinned by
// tests/dc-leader-election-selftest.cpp.
namespace DcLeaderElection
{
    // An alive tank bot on the reference's map, in group order.
    struct Candidate
    {
        bool runOwner = false;  // its own DcRunState is enabled
        bool mainTank = false;  // it is the tank PlayerbotAI::GetMainTankGuid names
    };

    // Index of the leader in `candidates`, or -1 when there is none.
    //
    // The leader is mod-playerbots' main tank, so the playerbots raid strategies
    // and dungeon clear agree on who tanks first: the member GetMainTankGuid
    // names (the Main Tank flag, else the first living tank within reach, in
    // group order).
    // GetMainTankGuid can name a real player, a dead or non-tank member (a
    // flagged Main Tank is not checked) or one on another map, which dungeon
    // clear cannot lead with; the first candidate, in the same group order,
    // leads then.
    //
    // A tank that holds a run wins over both: the run lives on the bot `dc on`
    // reached, and a new election mid-run would hand the lead to a tank with no
    // run, and nobody would drive.
    inline int Elect(std::vector<Candidate> const& candidates)
    {
        for (std::size_t i = 0; i < candidates.size(); ++i)
            if (candidates[i].runOwner)
                return static_cast<int>(i);
        for (std::size_t i = 0; i < candidates.size(); ++i)
            if (candidates[i].mainTank)
                return static_cast<int>(i);
        return candidates.empty() ? -1 : 0;
    }

    struct WayFacts
    {
        bool stays = false;        // the bot was told to stay
        bool tankGoes = false;     // the elected tank's run is on and not paused
        bool withPerson = false;   // the group is a dungeon purpose's party with a person
        bool personFirst = false;  // DungeonCompanyRules::Facts::first is that person
        bool held = false;         // the person said to wait
        bool ends = false;         // the party takes the way out
        bool personHere = false;   // the person is alive on the bot's map and in reach
        bool helps = false;        // the person fights out of reach (DungeonCompanyRules::Facts::helps)
    };

    enum class Way
    {
        Nobody,
        Tank,
        Person
    };

    // Behind whom a bot walks. The tank comes first: a run that is about to rest because the person takes the lead
    // still ends its fight or sequence with the party behind it.
    inline Way WayOf(WayFacts const& facts)
    {
        if (facts.stays)
            return Way::Nobody;
        // The party comes to the person's fight, the tank too; it begins no pull meanwhile (HoldsPull)
        if (facts.helps && !facts.ends && facts.personHere)
            return Way::Person;
        if (facts.tankGoes)
            return Way::Tank;

        bool const follows = facts.withPerson && facts.personFirst && !facts.held && !facts.ends && facts.personHere;
        return follows ? Way::Person : Way::Nobody;
    }
}

#endif
