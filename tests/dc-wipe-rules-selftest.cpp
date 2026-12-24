/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the rules for a wipe in a 5-man run (src/Ai/Dungeon/DungeonClear/Util/DcWipeRules.h,
// dungeons WD3b): the first wipe at a place recovers, the second at the same place ends the run, a boss down makes a
// new place, the retry wait, the recovery's deadline and the retry row's word. Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcRezDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWalkOutRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"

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

bool Same(char const* a, char const* b) { return a && b && std::strcmp(a, b) == 0; }

// === The party's death while the owner is away (dungeons WD23-ii) ===
// A model of the wiring (Action/DcWipeActions.cpp: NoteBody, Risen, the away wait in Execute) for five members that
// each die, release and rise at most once, in a generated interleaving. After every event each member's AI ticks in
// a random order and some ticks are skipped (a risen owner whose own tick comes after the others'). The invariant:
// a party that had nobody alive inside gets exactly one wipe decision, any other none, and no body of the live run
// takes the stock way. A ghost may give up instead of rising (past its bound): its way ends and it stays outside; the
// owner's ends the run. A party that died has its one decision then too, unless the owner gave up with a member inside
// (no_way_back: others are inside).
enum class Pos : uint8_t
{
    Alive,
    Body,
    Ghost,
};

enum class Ev : uint8_t
{
    Die,
    Release,
    Rise,
    GiveUp,
};

struct Member
{
    Pos pos = Pos::Alive;
    bool wayActive = false;  // DcWipeRecovery::active
    bool wayAlone = false;   // DcWipeRecovery::alone
    bool awayLive = false;   // DcAwayOwner::sinceMs != 0
    bool marked = false;     // DcAwayOwner::wiped
    bool held = false;       // a raiser may still come while it lies (the release hold)
};

struct Party
{
    std::array<Member, 5> m;
    std::size_t owner = 0;
    int wipes = 0;
    bool diedAll = false;
    bool stock = false;
    bool over = false;          // the owner gave up: the run ended, nothing counts after it
    bool leftInside = false;    // ... with a member inside (no_way_back)

    std::vector<DcWipeRules::Inside> Others(std::size_t self) const
    {
        std::vector<DcWipeRules::Inside> others;
        for (std::size_t j = 0; j < m.size(); ++j)
            if (j != self && m[j].pos != Pos::Ghost)
                others.push_back(DcWipeRules::Inside{m[j].pos == Pos::Alive, m[j].marked, m[j].wayActive});
        return others;
    }

    void MarkWays(bool wiped)
    {
        for (Member& x : m)
            if (x.pos != Pos::Ghost)
            {
                x.wayActive = true;
                x.wayAlone = false;
                if (wiped)
                    x.marked = true;
            }
    }

    void ClearAway()
    {
        for (Member& x : m)
            if (x.pos != Pos::Ghost)
                x.awayLive = x.marked = false;
    }

    void NoteBody(std::size_t i, bool held)
    {
        Member& self = m[i];
        if (self.pos != Pos::Body || self.wayActive)
            return;
        bool const ownerHere = m[owner].pos != Pos::Ghost;
        switch (DcWipeRules::OnBody(ownerHere || self.awayLive, DcWipeRules::AliveInside(Others(i), false), held))
        {
            case DcWipeRules::Death::Stock:
            case DcWipeRules::Death::Held:
                return;
            case DcWipeRules::Death::Alone:
                self.wayActive = true;
                self.wayAlone = true;
                if (i == owner && ownerHere)
                    for (std::size_t j = 0; j < m.size(); ++j)
                        if (j != i && m[j].pos != Pos::Ghost)
                        {
                            m[j].awayLive = true;
                            m[j].marked = false;
                        }
                return;
            case DcWipeRules::Death::Wipe:
                break;
        }
        if (!ownerHere)
        {
            MarkWays(true);
            return;
        }
        ++wipes;
        MarkWays(false);
    }

    void Risen(std::size_t i, bool alone)
    {
        bool const isOwner = i == owner;
        switch (DcWipeRules::OnRisen(isOwner, alone, true, false, DcWipeRules::AliveInside(Others(i), isOwner)))
        {
            case DcWipeRules::Rise::Leave:
            case DcWipeRules::Rise::Hold:
                return;
            case DcWipeRules::Rise::Rejoin:
                if (isOwner)
                    ClearAway();
                else if (!DcWipeRules::OwnerBackInside(m[owner].pos == Pos::Alive, m[owner].wayActive))
                {
                    if (!m[i].awayLive)
                    {
                        m[i].awayLive = true;
                        m[i].marked = false;
                    }
                    if (DcWipeRules::PartyDiedMeanwhile(Others(i)))
                        m[i].marked = true;
                }
                return;
            case DcWipeRules::Rise::Wipe:
                ++wipes;
                ClearAway();
                return;
        }
    }

    void GiveUp(std::size_t i)
    {
        Member& self = m[i];
        if (self.pos != Pos::Ghost || !self.wayActive)
            return;
        bool memberInside = false;
        for (std::size_t j = 0; j < m.size(); ++j)
            memberInside = memberInside || (j != i && m[j].pos != Pos::Ghost);
        DcWipeRules::GiveUp const decision = DcWipeRules::OnGiveUp(i == owner, self.wayAlone, memberInside);
        if (DcWipeRules::GiveUpWritesWipe(decision, self.wayAlone))
            ++wipes;
        self.wayActive = self.wayAlone = false;
        if (i == owner)
        {
            over = true;
            leftInside = memberInside;
        }
    }

    void Tick(std::size_t i)
    {
        if (over)
            return;
        Member& self = m[i];
        if (self.pos == Pos::Body)
        {
            NoteBody(i, self.held);
            return;
        }
        if (self.pos != Pos::Alive)
            return;
        if (self.wayActive)
        {
            bool const alone = self.wayAlone;
            self.wayActive = self.wayAlone = false;
            Risen(i, alone);
        }
        if (self.awayLive && i != owner && DcWipeRules::OwnerBackInside(m[owner].pos == Pos::Alive, m[owner].wayActive))
            self.awayLive = self.marked = false;
    }

    void Apply(std::size_t i, Ev ev)
    {
        if (over)
            return;
        Member& self = m[i];
        switch (ev)
        {
            case Ev::Die:
                self.pos = Pos::Body;
                break;
            case Ev::Release:
                NoteBody(i, false);  // the release hold is over
                stock = stock || !self.wayActive;
                self.pos = Pos::Ghost;
                break;
            case Ev::Rise:
                if (self.wayActive)
                    self.pos = Pos::Alive;
                break;
            case Ev::GiveUp:
                GiveUp(i);
                break;
        }
        bool anyAlive = false;
        for (Member const& x : m)
            anyAlive = anyAlive || x.pos == Pos::Alive;
        diedAll = diedAll || !anyAlive;
    }
};

// Plays the events; `ticks` lists the members that tick after each event, in that order (empty: all, in index order).
Party Play(std::size_t owner, std::vector<std::pair<std::size_t, Ev>> const& events,
           std::vector<std::vector<std::size_t>> const& ticks = {})
{
    Party party;
    party.owner = owner;
    for (std::size_t e = 0; e < events.size(); ++e)
    {
        party.Apply(events[e].first, events[e].second);
        if (e < ticks.size())
            for (std::size_t i : ticks[e])
                party.Tick(i);
        else
            for (std::size_t i = 0; i < party.m.size(); ++i)
                party.Tick(i);
    }
    for (int round = 0; round < 4; ++round)
        for (std::size_t i = 0; i < party.m.size(); ++i)
            party.Tick(i);
    return party;
}

// Generated orderings: every member dies with a chance (a party that never all dies needs no wipe), each one's
// die, release and rise interleaved at random with the others', bodies held for a raiser at random, the owner in
// every position. A step holds one event, or two deaths or two rises at once (one blow, ghosts that come in
// together); after each step every member ticks once, in a random order (a risen owner may tick after the others,
// a member risen beside the owner after it).
struct Sweep
{
    int orderings = 0;
    int diedAll = 0;
    int together = 0;
    int ownerGaveUp = 0;
    int leftInside = 0;
    int wrongWipes = 0;
    int stock = 0;
    std::string firstWrong;
};

Sweep Generated(int count)
{
    Sweep sweep;
    std::mt19937 rng(20261216u);
    for (int n = 0; n < count; ++n)
    {
        std::size_t const owner = static_cast<std::size_t>(n) % 5u;
        std::vector<std::size_t> slots;
        for (std::size_t i = 0; i < 5; ++i)
            if (rng() % 100u < 90u)
                slots.insert(slots.end(), 3, i);
        for (std::size_t k = slots.size(); k > 1; --k)
            std::swap(slots[k - 1], slots[rng() % k]);
        std::array<int, 5> seen{};
        std::vector<std::vector<std::pair<std::size_t, Ev>>> steps;
        for (std::size_t i : slots)
        {
            Ev ev = static_cast<Ev>(seen[i]++);
            if (ev == Ev::Rise && rng() % 100u < 20u)
                ev = Ev::GiveUp;
            if (!steps.empty() && ev != Ev::Release && steps.back().size() == 1 && steps.back()[0].second == ev &&
                rng() % 100u < 30u)
            {
                steps.back().emplace_back(i, ev);
                ++sweep.together;
            }
            else
                steps.push_back({{i, ev}});
        }
        Party party;
        party.owner = owner;
        for (std::size_t i = 0; i < 5; ++i)
            party.m[i].held = rng() % 100u < 30u;
        for (auto const& step : steps)
        {
            for (auto const& [i, ev] : step)
                party.Apply(i, ev);
            std::vector<std::size_t> order{0, 1, 2, 3, 4};
            for (std::size_t k = order.size(); k > 1; --k)
                std::swap(order[k - 1], order[rng() % k]);
            for (std::size_t i : order)
                party.Tick(i);
        }
        for (int round = 0; round < 4; ++round)
            for (std::size_t i = 0; i < 5; ++i)
                party.Tick(i);
        ++sweep.orderings;
        sweep.diedAll += party.diedAll ? 1 : 0;
        sweep.stock += party.stock ? 1 : 0;
        sweep.ownerGaveUp += party.over ? 1 : 0;
        sweep.leftInside += party.over && party.leftInside && party.diedAll && party.wipes == 0 ? 1 : 0;
        bool const right = !party.diedAll                        ? party.wipes == 0
                           : party.over && party.leftInside      ? party.wipes <= 1
                                                                 : party.wipes == 1;
        if (!right)
        {
            ++sweep.wrongWipes;
            if (sweep.firstWrong.empty())
            {
                sweep.firstWrong = "owner " + std::to_string(owner) + " wipes " + std::to_string(party.wipes) + ":";
                for (auto const& step : steps)
                {
                    sweep.firstWrong += " ";
                    for (auto const& [i, ev] : step)
                        sweep.firstWrong += std::string(ev == Ev::Die       ? "d"
                                                        : ev == Ev::Release ? "r"
                                                        : ev == Ev::Rise    ? "u"
                                                                            : "g") +
                                            std::to_string(i);
                }
            }
        }
    }
    return sweep;
}

// === The same with a person (groups-3 GC17, GC.9) ===
// Four bots, one of them the run's owner, and a person that has no AI: nothing marks it, nothing moves it, and it comes
// back early, late or never. The purpose looks once per step (DungeonCompanyRules::See, its own selftest) and counts
// the wipes; a word counts when the person says it inside after the last one. Invariants: no death ends the run, no
// bot takes the stock way or leaves; after a wipe the run goes again only on the person's word, and then it does once
// the bots are back; a party that lived on needs no word.
enum class Act : uint8_t
{
    Die,
    Release,
    Rise,
    GiveUp,  // the ghost's bound passed: risen by the spirit healer, alive outside
    WalkIn,  // and in again on foot
    Say,     // the person's word
};

struct Beside
{
    static constexpr std::size_t PERSON = 4;
    enum class At : uint8_t
    {
        Alive,
        Body,
        Ghost,
        Outside,
    };

    struct One
    {
        At at = At::Alive;
        bool way = false;
        bool alone = false;
        uint32_t wipesThen = 0;
    };

    DcWipeRules::Party party = DcWipeRules::PartyOf(false, true);
    std::array<One, 5> m;
    std::size_t owner = 0;
    bool awaits = false;  // the run paused for its owner
    bool hold = false;
    bool ended = false;
    bool stock = false;
    bool left = false;
    bool gaveUp = false;  // the owner
    int decided = 0;      // wipes the driver decided
    // The purpose's
    bool lived = true;
    uint32_t wipes = 0;
    uint32_t went = 0;
    bool word = false;
    bool unasked = false;  // the run went on after a wipe without a word

    bool Lives(std::size_t self) const
    {
        for (std::size_t j = 0; j < m.size(); ++j)
            if (j != self && m[j].at == At::Alive)
                return true;
        return false;
    }

    bool Going() const { return !awaits && !hold && !ended; }

    void MarkWays()
    {
        for (std::size_t j = 0; j < PERSON; ++j)
            if (m[j].at != At::Ghost && m[j].at != At::Outside)
                m[j].way = true, m[j].alone = false;
    }

    void Decide()
    {
        ++decided;
        // As a second wipe at one place, the case that ends a bots' run
        switch (DcWalkOutRules::OnWipeDecided(true, hold, DcWalkOutRules::Stage::NotStarted, party))
        {
            case DcWalkOutRules::AtWipe::Retry:
                hold = true;
                awaits = false;
                return;
            default:
                ended = true;
        }
    }

    void Body(std::size_t i)
    {
        One& self = m[i];
        if (self.way || !DcWipeRules::BotsRunBack(party))
            return;
        bool const ownerHere = m[owner].at == At::Alive || m[owner].at == At::Body;
        switch (DcWipeRules::OnBody(DcWipeRules::RunLive(party, ownerHere, false), Lives(i), false))
        {
            case DcWipeRules::Death::Alone:
                self.way = self.alone = true;
                self.wipesThen = wipes;
                awaits = awaits || i == owner;
                return;
            case DcWipeRules::Death::Wipe:
                if (ownerHere)
                    Decide();
                MarkWays();
                return;
            default:
                return;
        }
    }

    void Tick(std::size_t i)
    {
        One& self = m[i];
        if (i == PERSON || ended)
            return;
        if (self.at == At::Body)
            Body(i);
        if (self.at != At::Alive)
            return;
        if (self.way)
        {
            bool const alone = self.alone;
            self.way = self.alone = false;
            // Whom the bot finds alive inside vouches, also a person just risen
            bool const livedOn = DcWipeRules::LivedOn(party, Lives(i), self.wipesThen, wipes);
            switch (DcWipeRules::OnRisen(i == owner, alone, true, false, livedOn))
            {
                case DcWipeRules::Rise::Wipe:
                    Decide();
                    break;
                case DcWipeRules::Rise::Rejoin:
                    awaits = awaits && i != owner;
                    break;
                case DcWipeRules::Rise::Leave:
                    left = true;
                    break;
                default:
                    break;
            }
        }
        if (i != owner || !hold)
            return;
        bool back = true;
        for (std::size_t j = 0; j < m.size(); ++j)
            back = back && (!DcWipeRules::HoldCounts(party, j != PERSON, true) || m[j].at == At::Alive);
        switch (DcWalkOutRules::OnHoldStep(back, !back, true, DcWalkOutRules::Stage::NotStarted, party, 22u,
                                           back && went == wipes))
        {
            case DcWalkOutRules::AfterHold::Retry:
                hold = false;
                break;
            case DcWalkOutRules::AfterHold::Wait:
                break;
            default:
                ended = true;
        }
    }

    void Do(std::size_t i, Act act)
    {
        One& self = m[i];
        switch (act)
        {
            case Act::Die:
                if (self.at == At::Alive)
                    self.at = At::Body;
                return;
            case Act::Release:
                if (self.at != At::Body)
                    return;
                Tick(i);
                stock = stock || (i != PERSON && !self.way);
                self.at = At::Ghost;
                return;
            case Act::Rise:
                if (self.at == At::Ghost)
                    self.at = At::Alive;
                return;
            case Act::GiveUp:
                if (self.at != At::Ghost || !self.way)
                    return;
                switch (DcWipeRules::OnGiveUp(party, i == owner, self.alone, Lives(i)))
                {
                    case DcWipeRules::GiveUp::Hold:
                        hold = gaveUp = true;
                        awaits = false;
                        break;
                    case DcWipeRules::GiveUp::Healer:
                        break;
                    default:
                        ended = true;
                }
                self.way = self.alone = false;
                self.at = At::Outside;
                return;
            case Act::WalkIn:
                if (self.at == At::Outside)
                    self.at = At::Alive;
                return;
            case Act::Say:
                word = word || m[PERSON].at == At::Alive;
                return;
        }
    }

    // The purpose's look
    void Look()
    {
        bool lives = false;
        bool dead = false;
        bool bots = true;
        for (std::size_t j = 0; j < m.size(); ++j)
        {
            lives = lives || m[j].at == At::Alive;
            dead = dead || m[j].at == At::Body || m[j].at == At::Ghost;
            bots = bots && (j == PERSON || m[j].at == At::Alive);
        }
        if (lived && !lives && dead)
        {
            ++wipes;
            word = false;
        }
        lived = lives;
        if (bots && word)
            went = wipes;
        unasked = unasked || (wipes && !word && Going() && m[owner].at == At::Alive && !m[owner].way);
        left = left || DcWipeRules::AwayWaitEnds(party, false);
    }
};

struct BesideSweep
{
    int orders = 0;
    int wiped = 0;
    int never = 0;
    int early = 0;  // the person back before the owner, after a wipe
    int gaveUp = 0;
    int ended = 0;
    int stock = 0;
    int unasked = 0;
    int stuck = 0;
    int decided = 0;
};

// One party's order: every bot dies with a chance and comes back in one of two ways, the person perhaps never; the
// person says its word at random moments, and in half the orders once more at the end
BesideSweep GeneratedBeside(int count)
{
    BesideSweep sweep;
    std::mt19937 rng(20261224u);
    for (int n = 0; n < count; ++n)
    {
        Beside run;
        run.owner = static_cast<std::size_t>(n) % 4u;
        std::array<std::vector<Act>, 5> lines;
        for (std::size_t i = 0; i < 5; ++i)
        {
            if (rng() % 100u >= 90u)
                continue;
            lines[i] = {Act::Die, Act::Release};
            bool const comes = i != Beside::PERSON || rng() % 100u < 60u;
            if (i != Beside::PERSON && rng() % 100u < 20u)
                lines[i].insert(lines[i].end(), {Act::GiveUp, Act::WalkIn});
            else if (comes)
                lines[i].push_back(Act::Rise);
        }
        for (uint32_t said = rng() % 3u; said > 0; --said)
            lines[Beside::PERSON].insert(lines[Beside::PERSON].begin() + rng() % (lines[Beside::PERSON].size() + 1),
                                         Act::Say);
        std::array<std::size_t, 5> next{};
        bool personFirst = false;
        auto const step = [&run, &rng](std::vector<std::pair<std::size_t, Act>> const& acts)
        {
            for (auto const& [i, act] : acts)
                run.Do(i, act);
            std::array<std::size_t, 5> order{0, 1, 2, 3, 4};
            for (std::size_t k = order.size(); k > 1; --k)
                std::swap(order[k - 1], order[rng() % k]);
            bool const looksFirst = rng() % 2u;
            if (looksFirst)
                run.Look();
            for (std::size_t i : order)
                run.Tick(i);
            if (!looksFirst)
                run.Look();
        };
        for (;;)
        {
            std::vector<std::size_t> open;
            for (std::size_t i = 0; i < 5; ++i)
                if (next[i] < lines[i].size())
                    open.push_back(i);
            if (open.empty())
                break;
            std::vector<std::pair<std::size_t, Act>> acts;
            std::size_t const i = open[rng() % open.size()];
            acts.emplace_back(i, lines[i][next[i]++]);
            // Two at one blow
            std::size_t const other = open[rng() % open.size()];
            if (other != i && acts[0].second == Act::Die && lines[other][next[other]] == Act::Die)
                acts.emplace_back(other, lines[other][next[other]++]);
            step(acts);
            personFirst = personFirst || (run.wipes && run.m[Beside::PERSON].at == Beside::At::Alive &&
                                          run.m[run.owner].at == Beside::At::Ghost);
        }
        bool const inside = run.m[Beside::PERSON].at == Beside::At::Alive;
        if (inside && rng() % 2u)
            step({{Beside::PERSON, Act::Say}});
        for (int round = 0; round < 3; ++round)
            step({});

        ++sweep.orders;
        sweep.wiped += run.wipes ? 1 : 0;
        sweep.never += run.wipes && !inside ? 1 : 0;
        sweep.early += personFirst ? 1 : 0;
        sweep.gaveUp += run.gaveUp ? 1 : 0;
        sweep.ended += run.ended || run.left ? 1 : 0;
        sweep.stock += run.stock ? 1 : 0;
        sweep.unasked += run.unasked ? 1 : 0;
        // In the end every bot is inside again: it goes on exactly when nothing waits for the person
        sweep.stuck += run.Going() != (!run.wipes || run.word) ? 1 : 0;
        sweep.decided += !run.gaveUp && run.decided != static_cast<int>(run.wipes) ? 1 : 0;
    }
    return sweep;
}

void PersonRules()
{
    using namespace DcWipeRules;
    using DcWalkOutRules::AfterHold;
    using DcWalkOutRules::AtWipe;
    using DcWalkOutRules::Stage;
    using Whose = DcWipeRules::Party;

    Whose const person = PartyOf(false, true);
    Check(PartyOf(true, false) == Whose::Bots && PartyOf(false, false) == Whose::Other,
          "bots alone, and a player's group without a purpose, are what they were");
    Check(person == Whose::Person && PartyOf(true, true) == Whose::Person,
          "a dungeon with a person is its party's, also while the person is logged out");
    Check(BotsRunBack(Whose::Bots) && BotsRunBack(person) && !BotsRunBack(Whose::Other),
          "who runs back: bots alone and beside a person, not in another player's group");
    Check(RunLive(person, false, false) && !RunLive(Whose::Bots, false, false) && RunLive(Whose::Bots, false, true),
          "a person's party runs back without a run too, bots alone only to a live one");
    Check(!HoldCounts(person, false, true) && !HoldCounts(person, true, false) && HoldCounts(person, true, true) &&
              HoldCounts(Whose::Bots, true, false),
          "the hold beside a person counts the bots that go in");
    Check(KeepsHold(person, true) && !KeepsHold(person, false) && !KeepsHold(Whose::Bots, true),
          "an owner back from a second death goes on waiting for the person's answer");

    for (bool const ends : {false, true})
        for (bool const holdEnds : {false, true})
            for (Stage const stage : {Stage::NotStarted, Stage::Walking, Stage::Ended})
            {
                Check(OnWipeDecided(ends, holdEnds, stage, person) == AtWipe::Retry,
                      "a person's party regroups after every wipe");
                Check(OnWipeDecided(ends, holdEnds, stage, Whose::Bots) == OnWipeDecided(ends, holdEnds, stage, true) &&
                          OnWipeDecided(ends, holdEnds, stage, Whose::Other) ==
                              OnWipeDecided(ends, holdEnds, stage, false),
                      "the others decide a wipe as before");
                for (int due = 0; due < 3; ++due)
                    for (bool const answered : {false, true})
                    {
                        bool const retry = due == 1;
                        bool const missing = due == 2;
                        Check(OnHoldStep(retry, missing, ends, stage, person, 22u, answered) ==
                                      (due && answered ? AfterHold::Retry : AfterHold::Wait) &&
                                  !AsksDoorAfterHold(retry, missing, ends, stage, person),
                              "beside a person the hold ends in a retry on its word, or lasts");
                        Check(OnHoldStep(retry, missing, ends, stage, Whose::Bots, 22u, answered) ==
                                      OnHoldStep(retry, missing, ends, stage, true, 22u) &&
                                  AsksDoorAfterHold(retry, missing, ends, stage, Whose::Bots) ==
                                      AsksDoorAfterHold(retry, missing, ends, stage, true),
                              "the bots' hold ends as before, whatever is answered");
                    }
            }

    BesideSweep const sweep = GeneratedBeside(30000);
    std::cout << "beside a person: " << sweep.orders << " orders, " << sweep.wiped << " wiped, " << sweep.never
              << " never back, " << sweep.early << " back before the owner, " << sweep.gaveUp << " owners gave up\n";
    Check(sweep.wiped > 5000 && sweep.orders - sweep.wiped > 5000 && sweep.never > 1500 && sweep.early > 500 &&
              sweep.gaveUp > 1500,
          "the generator covers a person that comes back early, late and never");
    Check(sweep.ended == 0, "no order of deaths ends its run or sends a bot out: " + std::to_string(sweep.ended));
    Check(sweep.stock == 0, "no bot takes the stock way: " + std::to_string(sweep.stock));
    Check(sweep.unasked == 0, "no try after a wipe without the word: " + std::to_string(sweep.unasked));
    Check(sweep.stuck == 0, "with the word, or without a wipe, it goes on: " + std::to_string(sweep.stuck));
    Check(sweep.decided == 0, "one decision per wipe: " + std::to_string(sweep.decided));
}

// The raise of a person, and what a death may do to its run
void PersonRaise()
{
    using namespace DcRezDecision;
    auto const dead = [](bool bot, bool offered = false, bool unsafe = false)
    {
        DcRezDecision::Member member;
        member.isDead = true;
        member.isBot = bot;
        member.offered = offered;
        member.corpseUnsafe = unsafe;
        return member;
    };
    DcRezDecision::Member healer;
    healer.isBot = healer.canRezClass = healer.isHealerRole = true;
    DcRezDecision::Member tank;
    tank.isBot = tank.isTankRole = true;
    Inputs in;
    in.nowMs = 200000u;
    in.pendingSinceMs = 190000u;

    Result const first = Decide(in, {dead(false), healer, tank});
    Check(first.outcome == Outcome::Hold && first.reason == Reason::Recovering && first.targetIdx == 0,
          "a bot healer raises a dead person as it does a member");
    Result const offered = Decide(in, {dead(false, true), healer, tank});
    Check(offered.outcome == Outcome::None && offered.reason == Reason::PersonDecides && offered.pairs.empty(),
          "once per death: a person that had its offer is left to answer it");
    in.pendingSinceMs = 1u;
    Check(Decide(in, {dead(false, true), healer, tank}).outcome == Outcome::None, "and no clock runs out over it");
    in.pendingSinceMs = 190000u;
    Result const both = Decide(in, {dead(false, true), dead(true), healer});
    Check(both.outcome == Outcome::Hold && both.targetIdx == 1 && both.pairs.size() == 1 && both.pairs[0].second == 1,
          "a dead bot beside it is raised");
    Check(Decide(in, {dead(false, true), dead(true, false, true), healer}).reason == Reason::UnsafeStandDown,
          "one offered and one out of reach: nobody walks");
    Check(Decide(in, {dead(false, true), dead(true, true)}).reason == Reason::Wipe, "all dead stays a wipe");

    for (Reason const reason : {Reason::Wipe, Reason::NoRezzer, Reason::TimedOut})
    {
        Result verdict;
        verdict.outcome = Outcome::Disable;
        verdict.reason = reason;
        Check(!DeathActs(verdict, true, true) && !DeathActs(verdict, false, true), "no death ends a person's run");
        Check(DeathActs(verdict, false, false) && DeathActs(verdict, true, false) == (reason != Reason::NoRezzer),
              "the bots' runs end as before");
    }
    Result regroup;
    regroup.outcome = Outcome::Regroup;
    Check(DeathActs(regroup, false, true) && DeathActs(regroup, false, false), "a raid regroups with a person too");
    Check(!DeathActs(first, true, true) && !DeathActs(first, true, false), "a recovery under way ends nothing");
}
}  // namespace

int main()
{
    PersonRules();
    PersonRaise();
    using DcWipeRules::Hold;
    using DcWipeRules::Next;

    // The place: first wipe recovers, the second at the same place ends, a boss down starts a new place.
    DcWipeRules::Count count;
    Check(DcWipeRules::OnWipe(count, 0) == Next::Recover, "first wipe before any boss: recover");
    Check(count.point == 0 && count.wipes == 1, "first wipe counted at place 0");
    Check(DcWipeRules::OnWipe(count, 0) == Next::End, "second wipe at the same place: end");

    DcWipeRules::Count moved;
    Check(DcWipeRules::OnWipe(moved, 1) == Next::Recover, "first wipe after one boss: recover");
    Check(DcWipeRules::OnWipe(moved, 2) == Next::Recover, "a boss down since: a new place recovers");
    Check(moved.point == 2 && moved.wipes == 1, "the new place counts from one");
    Check(DcWipeRules::OnWipe(moved, 2) == Next::End, "second wipe at the new place: end");

    DcWipeRules::Count fresh;
    Check(DcWipeRules::OnWipe(fresh, 3) == Next::Recover, "a fresh run's first wipe at place 3: recover");

    // The clock: a stamp of 0 is never overdue, the difference wraps.
    Check(!DcWipeRules::Overdue(0, 999999u, 10u), "no stamp: never overdue");
    Check(DcWipeRules::Overdue(1000u, 4000u, 3000u), "exactly the budget: overdue");
    Check(!DcWipeRules::Overdue(1000u, 3999u, 3000u), "just under the budget: not yet");
    Check(DcWipeRules::Overdue(0xFFFFFF00u, 0x00000F00u, 3000u), "wrapped clock: overdue");

    // The hold: waits while members are missing, retries once all are back and the wait passed, ends past the
    // deadline with members missing.
    uint32_t const wipe = 5000u;
    uint32_t const wait = 30000u;
    Check(DcWipeRules::HoldStep(false, 0, wipe, wipe + 60000u, wait) == Hold::Wait, "members outside: wait");
    Check(DcWipeRules::HoldStep(true, 0, wipe, wipe + 60000u, wait) == Hold::Wait, "all back, not stamped: wait");
    Check(DcWipeRules::HoldStep(true, wipe + 60000u, wipe, wipe + 60000u + wait - 1u, wait) == Hold::Wait,
          "all back, the wait runs: wait");
    Check(DcWipeRules::HoldStep(true, wipe + 60000u, wipe, wipe + 60000u + wait, wait) == Hold::Retry,
          "all back, the wait passed: retry");
    Check(DcWipeRules::HoldStep(true, wipe + 60000u, wipe, wipe + 60000u, 0) == Hold::Retry,
          "no wait configured: retry at once");
    Check(DcWipeRules::HoldStep(false, 0, wipe, wipe + DcWipeRules::kRecoveryMs - 1u, wait) == Hold::Wait,
          "members outside just before the deadline: wait");
    Check(DcWipeRules::HoldStep(false, 0, wipe, wipe + DcWipeRules::kRecoveryMs, wait) == Hold::End,
          "members outside at the deadline: end");
    Check(DcWipeRules::HoldStep(true, wipe + 1000u, wipe, wipe + DcWipeRules::kRecoveryMs + 1u, wait) == Hold::Retry,
          "all back past the deadline: retry, the deadline only ends a missing party");

    // The row.
    Check(Same(DcWipeRules::RetryWord(), "retry"), "retry row word");

    // A death short of a wipe (dungeons WD19): the tank (the owner) dies first and releases while the others fight,
    // one member and then another die, the last one dies: only that last death is a wipe.
    using DcWipeRules::Death;
    using DcWipeRules::GiveUp;
    using DcWipeRules::Rise;
    Check(DcWipeRules::OnBody(true, true, true) == Death::Held, "tank dead, healer alive beside: the body waits");
    Check(DcWipeRules::OnBody(true, true, false) == Death::Alone,
          "tank dead, others alive, no raiser comes: it releases on its own way back, no wipe, no end");
    Check(DcWipeRules::OnBody(true, true, false) == Death::Alone, "a second member dies, others alive: its own way");
    Check(DcWipeRules::OnBody(true, false, false) == Death::Wipe,
          "the last living member dies after an early release (the owner away): the party's wipe");
    Check(DcWipeRules::OnBody(true, false, true) == Death::Wipe, "nobody alive inside: a hold cannot matter, wipe");
    Check(DcWipeRules::OnBody(false, true, false) == Death::Stock, "no live run in this instance: the stock release");
    Check(DcWipeRules::OnBody(false, false, false) == Death::Stock, "no live run, all dead: the stock release");

    // The owner away: the away marker keeps the run live for the members inside, for this instance, within the bound.
    DcAwayOwner away;
    Check(!DcWipeRules::AwayOwnerLive(away, 7u, 1000u), "no marker: no owner away");
    away.instanceId = 7u;
    away.sinceMs = wipe;
    Check(DcWipeRules::AwayOwnerLive(away, 7u, wipe + 60000u), "owner away in this instance: the run is live");
    Check(!DcWipeRules::AwayOwnerLive(away, 8u, wipe + 60000u), "another instance: not this run");
    Check(DcWipeRules::AwayOwnerLive(away, 7u, wipe + DcWipeRules::kRecoveryMs - 1u), "just before the bound: live");
    Check(!DcWipeRules::AwayOwnerLive(away, 7u, wipe + DcWipeRules::kRecoveryMs), "at the bound: no longer");

    // A boss the members kill while the owner is away (review of WD17/19/20): kept on the members' markers, written
    // by the owner once, in order, when it is back.
    {
        DcAwayOwner a{7u, wipe, false};
        DcAwayOwner b{7u, wipe, false};
        DcAwayOwner c{7u, wipe, false};
        // The first boss (bit 1) falls with bit 0 down before: every member on the map keeps it.
        Check(DcWipeRules::NoteAwayCredit(a, 7u, 0x3u, 0x2u) && DcWipeRules::NoteAwayCredit(b, 7u, 0x3u, 0x2u),
              "a boss credited while the owner is away: kept on the members' markers");
        Check(a.credits.size() == 1u && a.credits[0].bits == 0x2u && a.credits[0].completedMask == 0x3u,
              "the kept credit holds its bit and the mask after it (the row's index)");
        Check(!DcWipeRules::NoteAwayCredit(a, 7u, 0x3u, 0x2u) && a.credits.size() == 1u,
              "the same bit again: kept once");
        Check(!DcWipeRules::NoteAwayCredit(a, 8u, 0x2u, 0x2u) && a.credits.size() == 1u,
              "another instance's credit: not this run's");
        Check(!DcWipeRules::NoteAwayCredit(a, 7u, 0x3u, 0u), "no bit: nothing kept");
        // The second boss (bit 3) falls later; member c rose inside only after the first (it holds the second only).
        Check(DcWipeRules::NoteAwayCredit(a, 7u, 0xbu, 0x8u) && DcWipeRules::NoteAwayCredit(b, 7u, 0xbu, 0x8u) &&
                  DcWipeRules::NoteAwayCredit(c, 7u, 0xbu, 0x8u),
              "a second boss while the owner is still away: kept after the first");
        DcAwayOwner other{9u, wipe, false};
        DcWipeRules::NoteAwayCredit(other, 9u, 0x1u, 0x1u);
        // c first, so the order comes from the masks, not from the member read first.
        std::vector<DcAwayCredit> const missed = DcWipeRules::MissedCredits({&c, &a, &b, &other, nullptr}, 7u);
        Check(missed.size() == 2u, "the owner back: two bosses down, two boss rows (none lost, none twice)");
        Check(missed.size() == 2u && missed[0].bits == 0x2u && missed[0].completedMask == 0x3u &&
                  missed[1].bits == 0x8u && missed[1].completedMask == 0xbu,
              "the rows in the order the bosses fell, each with its own index");
        Check(DcWipeRules::MissedCredits({&other}, 7u).empty(), "another instance's marker: no row");
        Check(DcWipeRules::MissedCredits({&away}, 7u).empty(), "no boss down while away: no row");

        // Two bosses in one fight: one credit of two bits, written as one credit.
        DcAwayOwner both{7u, wipe, false};
        DcWipeRules::NoteAwayCredit(both, 7u, 0x7u, 0x6u);
        std::vector<DcAwayCredit> const one = DcWipeRules::MissedCredits({&both, &both}, 7u);
        Check(one.size() == 1u && one[0].bits == 0x6u, "two bosses in one credit: one entry, read once");

        // A member that sees the owner alive before the owner's rise read the markers keeps its credits.
        DcWipeRules::EndAwayWait(a);
        Check(!DcWipeRules::AwayOwnerLive(a, 7u, wipe + 1000u) && a.credits.size() == 2u && a.instanceId == 7u,
              "a member's own end of the wait: no longer waiting, its credits stay for the owner");
        Check(DcWipeRules::MissedCredits({&a}, 7u).size() == 2u, "the owner reads them after the member's end");
        DcAwayOwner bare{7u, wipe, true};
        DcWipeRules::EndAwayWait(bare);
        Check(bare.instanceId == 0u && bare.sinceMs == 0u && !bare.wiped, "nothing kept: the marker is cleared");
    }

    // Rising inside after the way back.
    Check(DcWipeRules::OnRisen(false, true, true, false, true) == Rise::Rejoin,
          "a ghost returns while the others fight: it rejoins");
    Check(DcWipeRules::OnRisen(true, true, true, false, true) == Rise::Rejoin,
          "the owner's ghost returns with all others alive: the run goes on");
    Check(DcWipeRules::OnRisen(true, true, true, false, false) == Rise::Wipe,
          "the owner returns and nobody is alive inside: the wipe is decided now");
    Check(DcWipeRules::OnRisen(false, true, true, false, false) == Rise::Rejoin,
          "a member returns with nobody inside, the run live (owner away): it rejoins and waits");
    Check(DcWipeRules::OnRisen(true, false, true, false, false) == Rise::Hold, "the owner after a wipe: the hold");
    Check(DcWipeRules::OnRisen(false, false, true, false, true) == Rise::Hold, "a member after a wipe: the hold");
    Check(DcWipeRules::OnRisen(false, false, false, true, false) == Rise::Leave, "the run ended at the wipe: leave");
    Check(DcWipeRules::OnRisen(false, true, false, false, true) == Rise::Leave,
          "a lone ghost returns to a run that ended meanwhile: leave");

    // The whole sequence: early release, the rest die while the owner is away, the owner rises: the first wipe at
    // the place recovers (retry), the second there ends.
    DcWipeRules::Count place;
    Check(DcWipeRules::OnBody(true, false, false) == Death::Wipe &&
              DcWipeRules::OnRisen(true, true, true, false, false) == Rise::Wipe &&
              DcWipeRules::OnWipe(place, 0) == Next::Recover,
          "early release then all dead: wipe, first at the place, retry");
    Check(DcWipeRules::OnWipe(place, 0) == Next::End, "the same again at that place: the run ends");

    // A ghost that never comes back, bounded by kRecoveryMs.
    Check(DcWipeRules::OnGiveUp(false, true, false) == GiveUp::Healer, "a member's lone ghost gives up: spirit healer");
    Check(DcWipeRules::OnGiveUp(false, false, false) == GiveUp::Healer,
          "a member after a wipe gives up: spirit healer");
    Check(DcWipeRules::OnGiveUp(true, true, true) == GiveUp::EndFailed,
          "the owner's lone ghost never back, others alive: the run fails, the members leave");
    Check(DcWipeRules::OnGiveUp(true, false, false) == GiveUp::EndWipedOut,
          "the owner after a wipe gives up: wiped out");
    Check(DcWipeRules::OnGiveUp(true, true, false) == GiveUp::EndWipedOut,
          "the owner's lone ghost never back, nobody inside: wiped out");
    Check(DcWipeRules::GiveUpWritesWipe(GiveUp::EndWipedOut, true), "an own way back ending wiped out has the row");
    Check(!DcWipeRules::GiveUpWritesWipe(GiveUp::EndWipedOut, false), "a counted wipe writes no second row");
    Check(Same(DcWipeRules::BackWord(), "back"), "back row word");

    // The party's death while the owner is away (dungeons WD23-ii). WD22's party (ws-289-1-r2): members 0 and 1
    // die and release, the owner (2) dies and releases, 3 lies held for the raiser 4, 4 dies last (nobody alive: the
    // marks), 4 and 3 release, 1 rises (nobody alive inside), then 0 (only 1 alive, marked), then the owner.
    {
        std::vector<std::pair<std::size_t, Ev>> const wd22 = {
            {0, Ev::Die},     {0, Ev::Release}, {1, Ev::Die},  {1, Ev::Release}, {2, Ev::Die},
            {2, Ev::Release}, {3, Ev::Die},     {4, Ev::Die},  {4, Ev::Release}, {3, Ev::Release},
            {1, Ev::Rise},    {0, Ev::Rise},    {2, Ev::Rise}, {4, Ev::Rise},    {3, Ev::Rise}};
        Party const party = Play(2, wd22);
        Check(party.diedAll && party.wipes == 1,
              "WD22's order: the second riser beside a marked first one is marked too, the owner decides the wipe");
        // The same, with the owner risen but not yet ticked while the two inside tick: their marks stay until the
        // owner's rise has read them.
        std::vector<std::vector<std::size_t>> ticks(wd22.size(), std::vector<std::size_t>{0, 1, 2, 3, 4});
        ticks[12] = {0, 1};
        ticks[13] = {0, 1, 2, 3, 4};
        Party const late = Play(2, wd22, ticks);
        Check(late.diedAll && late.wipes == 1, "the owner's tick after the members': the wipe is still decided");
        // A member that lived through the owner's absence: no wipe.
        std::vector<std::pair<std::size_t, Ev>> const lived = {{2, Ev::Die},     {2, Ev::Release}, {0, Ev::Die},
                                                               {0, Ev::Release}, {0, Ev::Rise},    {2, Ev::Rise}};
        Party const lone = Play(2, lived);
        Check(!lone.diedAll && lone.wipes == 0, "members alive throughout: no wipe");
    }
    {
        Sweep const sweep = Generated(30000);
        Check(sweep.diedAll > 5000 && sweep.orderings - sweep.diedAll > 1000 && sweep.together > 5000,
              "the generator covers parties that all died (" + std::to_string(sweep.diedAll) +
                  "), parties that did not, and steps of two at once (" + std::to_string(sweep.together) + ")");
        Check(sweep.wrongWipes == 0, "generated orderings: exactly one wipe decision when the party died, else none (" +
                                         std::to_string(sweep.wrongWipes) + " wrong; first: " + sweep.firstWrong + ")");
        Check(sweep.ownerGaveUp > 2000,
              "the generator covers owners that give up (" + std::to_string(sweep.ownerGaveUp) +
                  "), of them a party that died, a member inside, no row: " + std::to_string(sweep.leftInside));
        Check(sweep.stock == 0, "generated orderings: no body of the live run takes the stock way");
    }

    std::cout << "dc-wipe-rules: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
