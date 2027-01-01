/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the stranded-member rule's two clocks (src/Ai/Dungeon/DungeonClear/Util/DcStrandedDecision.h,
// dungeons WDL3): the no-progress clock as before (a fight in the party or a fresh stamp holds it), and the wait's own
// clock, which every wait ends by: a member out of range past twice the window is recovered however often the
// no-progress clock was re-armed meanwhile; the anchor's own fight and the member's own move (awareness-9 BE1a, not
// the leader coming to it) end it; a member's fight far off does not. Either clock moves only a member that was itself
// out of range for the window (groups-4 GD.12). Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>`
// (tests/selftests.json).
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcStrandedDecision.h"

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

using DcStrandedDecision::Inputs;
using DcStrandedDecision::Member;

Member Bot(float distToTank, bool tank = false)
{
    Member m;
    m.isBot = true;
    m.isAlive = true;
    m.onMap = true;
    m.isTank = tank;
    m.distToTank = distToTank;
    m.x = distToTank;  // the tank stands at the origin, unless a case moves it
    return m;
}

// `m` walks to `yards` from a tank at the origin.
void Stand(Member& m, float yards)
{
    m.x = yards;
    m.distToTank = yards;
}

// Tank, two members close, a healer 55 yd off (the Deadmines case).
std::vector<Member> Party(float healerYards)
{
    std::vector<Member> party = {Bot(0.0f, true), Bot(5.0f), Bot(8.0f), Bot(healerYards)};
    for (std::size_t i = 0; i < party.size(); ++i)
        party[i].id = 100 + i;
    return party;
}

// The clocks as the glue keeps them over a run of ticks, one second apart; `rearm(tick)` re-arms the no-progress
// clock on that tick (a fight somewhere, a kill), `anchorFights(tick)` is the tank's own fight. Returns the tick
// (seconds) the recovery fires, -1 if it never does within `ticks`; `byBound` reports which clock fired, `taken` whom
// it moves. `partyAt(tick)` is the party on that tick.
template <typename PartyAt, typename Rearm, typename AnchorFights>
int RunOf(PartyAt partyAt, int ticks, Rearm rearm, AnchorFights anchorFights, bool& byBound, std::vector<int>& taken,
          uint32_t start = 1000)
{
    std::vector<DcStrandedDecision::OutSince> out;
    uint32_t progress = start;
    for (int t = 0; t <= ticks; ++t)
    {
        uint32_t const now = start + static_cast<uint32_t>(t) * 1000u;
        if (rearm(t))
            progress = now;
        Inputs in;
        in.nowMs = now;
        in.lastProgressMs = progress;
        in.noProgressTimeoutMs = 60000;
        in.partyEngaged = rearm(t);
        in.anchorEngaged = anchorFights(t);
        std::vector<Member> party = partyAt(t);
        in.strandedSinceMs = DcStrandedDecision::NoteOut(in, party, out);
        DcStrandedDecision::Result const r = DcStrandedDecision::Decide(in, party);
        if (r.recover)
        {
            byBound = r.byBound;
            taken = r.strandedIdx;
            return t;
        }
    }
    return -1;
}

template <typename Rearm, typename AnchorFights>
int Run(std::vector<Member> const& party, int ticks, Rearm rearm, AnchorFights anchorFights, bool& byBound,
        uint32_t start = 1000)
{
    std::vector<int> taken;
    return RunOf([&party](int) { return party; }, ticks, rearm, anchorFights, byBound, taken, start);
}
}  // namespace

int main()
{
    auto const never = [](int) { return false; };
    bool byBound = false;

    // The no-progress clock alone, unchanged: a frozen run recovers its stray at the window, by that clock.
    Check(Run(Party(55.0f), 300, never, never, byBound) == 60 && !byBound, "a frozen run: the clock at 60 s");

    // The Deadmines fault: something re-arms the no-progress clock every 30 s (a member's fight, a kill) while the
    // healer stays 55 yd off. Before: never. Now: the wait's own bound at 120 s.
    auto const every30 = [](int t) { return t % 30 == 0; };
    Check(Run(Party(55.0f), 1200, every30, never, byBound) == 120 && byBound, "re-armed every 30 s: the bound");
    // A fight that lasts (a member fighting far off, partyEngaged all along) holds only the old clock.
    auto const always = [](int) { return true; };
    Check(Run(Party(55.0f), 1200, always, never, byBound) == 120 && byBound, "a member's fight all along: the bound");

    // The tank's own fight stops the wait's clock: the healer standing back in a fight is no stray; the wait starts
    // again when the fight ends (fight 0-99 s, then 120 s from 100 s).
    auto const tankFights = [](int t) { return t < 100; };
    Check(Run(Party(55.0f), 1200, tankFights, tankFights, byBound) == 160 && !byBound,
          "the tank's fight: the old clock 60 s after it, as the member's own");
    Check(Run(
              Party(55.0f), 1200, [](int t) { return t < 100 || t % 30 == 0; }, tankFights, byBound) == 220 &&
              byBound,
          "the tank's fight, then re-arms: the bound 120 s after the fight");

    // No stray, no recovery, by either clock; a member inside the spread is no stray.
    Check(Run(Party(20.0f), 1200, every30, never, byBound) == -1, "within the spread: never");

    // Groups-4 GD.12: only a member that was itself out of range for the window is moved.
    {
        using DcStrandedDecision::OutSince;
        std::vector<int> taken;
        // The healer out from tick `healerFrom`, the third member from `thirdFrom` (never: a tick past the run).
        auto const outFrom = [](int healerFrom, int thirdFrom)
        {
            return [healerFrom, thirdFrom](int t)
            {
                std::vector<Member> party = Party(t >= healerFrom ? 55.0f : 8.0f);
                Stand(party[2], t >= thirdFrom ? 40.0f : 8.0f);
                return party;
            };
        };
        Check(RunOf(outFrom(100, 9999), 102, never, never, byBound, taken) == -1, "a stale run, out for 2 s: stays");
        Check(RunOf(outFrom(100, 9999), 600, never, never, byBound, taken) == 160 && !byBound,
              "a stale run: taken when its own minute is over");
        Check(RunOf(outFrom(39, 98), 600, [](int t) { return t == 40; }, never, byBound, taken) == 100 &&
                  taken == std::vector<int>{3},
              "out for 61 s and for 2 s: one taken");
        Check(RunOf([](int t) { return Party(t % 50 < 49 ? 55.0f : 8.0f); }, 1200, never, never, byBound, taken) == -1,
              "dips in and out: never");
        Check(Run(Party(55.0f), 17 * 60, every30, never, byBound) == 120 && byBound,
              "the 17-minute wait still ends at the bound");
        // The party's wait goes from one member to the next: the first walked back, so the second has its own bound.
        auto const relay = [](int t)
        {
            std::vector<Member> party = Party(t < 70 ? 55.0f : 8.0f);
            Stand(party[2], t >= 65 ? 40.0f : 8.0f);
            return party;
        };
        Check(RunOf(relay, 600, every30, never, byBound, taken) == 185 && byBound && taken == std::vector<int>{2},
              "one after the other: the second has its own two minutes");

        // The move (the glue's Recover) asks IsTaken with OutFor: it names whom the verdict named.
        std::vector<OutSince> out;
        Inputs in;
        in.lastProgressMs = 1000;
        std::vector<Member> party;
        for (int t : {39, 98, 100})
        {
            in.nowMs = 1000 + static_cast<uint32_t>(t) * 1000;
            party = outFrom(39, 98)(t);
            DcStrandedDecision::NoteOut(in, party, out);
        }
        std::vector<int> moved;
        std::vector<uint64_t> movedIds;
        for (std::size_t i = 0; i < party.size(); ++i)
        {
            Member row = party[i];
            row.outMs = DcStrandedDecision::OutFor(out, row.id, in.nowMs);
            if (!DcStrandedDecision::IsTaken(row, in.maxSpread, in.gateSpread, in.noProgressTimeoutMs))
                continue;
            moved.push_back(static_cast<int>(i));
            movedIds.push_back(row.id);
        }
        Check(moved == std::vector<int>{3} && moved == DcStrandedDecision::Decide(in, party).strandedIdx,
              "the move brings whom the verdict named");
        // The one left keeps its time, and the wait goes on from it: its bound is its own two minutes.
        Check(DcStrandedDecision::SinceAfterRescue(out, movedIds, in.nowMs) == 99000 && out.size() == 1 &&
                  DcStrandedDecision::OutFor(out, 102, in.nowMs) == 2000 &&
                  DcStrandedDecision::OutFor(out, 103, in.nowMs) == 0,
              "after the rescue: the one left keeps its time, the one moved begins anew");
        Check(DcStrandedDecision::SinceAfterRescue(out, {102}, in.nowMs) == 0 && out.empty(),
              "after the rescue: nobody else out, no wait");

        // The time ends with the stray and in the tank's fight; a first tick at 0 ms counts as none.
        party = Party(55.0f);
        in.nowMs = 0;
        DcStrandedDecision::NoteOut(in, party, out);
        Check(party[3].outMs == 0 && out.size() == 1, "armed on a zero stamp: no time yet");
        in.nowMs = 61000;
        in.anchorEngaged = true;
        DcStrandedDecision::NoteOut(in, party, out);
        Check(party[3].outMs == 0 && out.empty(), "the tank fights: no member's time runs");
    }

    // Awareness-9 BE1a: only the member's own move ends its time out of range, not the leader coming to it.
    {
        std::vector<int> taken;
        // The leader at `tankX` of a standing healer (at 55 yd): every 27 s it walks back to 15 yd from it.
        auto const walkBack = [](int t)
        {
            float const tankX = t % 27 < 15 ? 0.0f : 40.0f;
            std::vector<Member> party = Party(55.0f);
            party[0].x = tankX;
            party[1].x = tankX + 5.0f;
            party[2].x = tankX + 8.0f;
            party[3].distToTank = 55.0f - tankX;
            return party;
        };
        Check(RunOf(walkBack, 600, every30, never, byBound, taken) == 120 && byBound && taken == std::vector<int>{3},
              "the leader walks back four times to a standing member: taken at the bound");
        auto const fightBetween = [](int t) { return t >= 100 && t < 110; };
        Check(RunOf(walkBack, 600, every30, fightBetween, byBound, taken) == 230 && byBound,
              "a fight between clears it: the bound from the fight's end");

        // The healer follows 12 yd every 27 s and stays 55 yd behind: the tank goes on as far.
        auto const follows = [](int t)
        {
            float const walked = 12.0f * static_cast<float>(t / 27);
            std::vector<Member> party = Party(55.0f);
            for (Member& m : party)
                m.x += walked;
            return party;
        };
        Check(RunOf(follows, 600, every30, never, byBound, taken) == -1,
              "a member that follows 10 yd each time: never");

        // The third member stands 40 yd off while the healer walks about out of range.
        auto const oneMoves = [](int t)
        {
            std::vector<Member> party = Party(55.0f);
            Stand(party[2], 40.0f);
            party[3].y = t / 27 % 2 ? 12.0f : 0.0f;
            return party;
        };
        Check(RunOf(oneMoves, 600, every30, never, byBound, taken) == 120 && taken == std::vector<int>{2},
              "one moves, another stands: only the standing one is taken");

        // Under 10 yd: back by its own walk ends the time; the leader coming to it does not.
        std::vector<DcStrandedDecision::OutSince> out;
        Inputs in;
        in.nowMs = 1000;
        std::vector<Member> party = Party(30.0f);
        DcStrandedDecision::NoteOut(in, party, out);
        Stand(party[3], 24.0f);
        in.nowMs = 2000;
        DcStrandedDecision::NoteOut(in, party, out);
        Check(out.empty(), "back with the party by its own walk: its time ends");
        party = Party(30.0f);
        DcStrandedDecision::NoteOut(in, party, out);
        party[0].x = 10.0f;
        party[3].distToTank = 20.0f;
        in.nowMs = 3000;
        DcStrandedDecision::NoteOut(in, party, out);
        Check(out.size() == 1 && party[3].outMs == 0, "the leader came to it: its time is kept, it is no stray");
    }

    // A stray that comes back ends the wait: its clock starts afresh on the next stray.
    {
        uint32_t since = DcStrandedDecision::NextStrandedSince(0, true, false, 5000);
        Check(since == 5000, "a stray arms the wait's clock");
        Check(DcStrandedDecision::NextStrandedSince(since, true, false, 9000) == 5000, "it keeps its first tick");
        Check(DcStrandedDecision::NextStrandedSince(since, false, false, 9000) == 0, "no stray: stopped");
        Check(DcStrandedDecision::NextStrandedSince(since, true, true, 9000) == 0, "the tank fights: stopped");
        Check(DcStrandedDecision::NextStrandedSince(0, true, false, 0) == 1, "armed on a zero stamp: never 0");
    }

    // The feature off or the timeout 0 disables both clocks.
    {
        Inputs in;
        in.nowMs = 500000;
        in.lastProgressMs = 1000;
        in.strandedSinceMs = 1000;
        in.enabled = false;
        Check(!DcStrandedDecision::Decide(in, Party(55.0f)).recover, "feature off: never");
        in.enabled = true;
        in.noProgressTimeoutMs = 0;
        Check(!DcStrandedDecision::Decide(in, Party(55.0f)).recover, "timeout 0: never");
    }

    // A human, a dead member and the anchor are never strays.
    {
        std::vector<Member> party = Party(55.0f);
        party[3].isBot = false;
        Check(Run(party, 600, every30, never, byBound) == -1, "a human: never");
        party[3].isBot = true;
        party[3].isAlive = false;
        Check(Run(party, 600, every30, never, byBound) == -1, "a dead member: the rez recovery's");
    }

    // Groups-4 GD.1: one told to "wait here" is no stray by either clock, and the move, which asks each member again
    // (the glue's Recover), leaves it where it is while it brings another. Freed, it is a stray like any other.
    {
        std::vector<Member> party = Party(55.0f);
        party[3].waits = true;
        Check(Run(party, 600, never, never, byBound) == -1, "waits: the frozen run's clock leaves it");
        Check(Run(party, 600, every30, never, byBound) == -1, "waits: the wait's bound leaves it");
        party[2].distToTank = 70.0f;
        Check(Run(party, 600, never, never, byBound) == 60, "waits: another stray is still recovered");
        Inputs in;
        std::vector<int> moved;
        for (std::size_t i = 0; i < party.size(); ++i)
        {
            Member row = party[i];
            row.outMs = in.noProgressTimeoutMs;
            if (DcStrandedDecision::IsTaken(row, in.maxSpread, in.gateSpread, in.noProgressTimeoutMs))
                moved.push_back(static_cast<int>(i));
        }
        Check(moved == std::vector<int>{2}, "waits: the move brings the stray and not the one that waits");
        party[2].distToTank = 8.0f;
        party[2].distToGate = party[3].distToGate = 40.0f;
        Check(DcStrandedDecision::IsStray(party[2], 60.0f, 20.0f) &&
                  !DcStrandedDecision::IsStray(party[3], 25.0f, 20.0f),
              "waits: nor is it one of the camp's strays");
        party[3].waits = false;
        Check(Run(party, 600, never, never, byBound) == 60, "waits: freed, it is recovered again");
    }

    // The bound across the clock's wrap.
    Check(Run(Party(55.0f), 600, every30, never, byBound, 0xFFFF0000u) == 120 && byBound, "across the wrap");

    // The line's words.
    Check(std::string(DcStrandedDecision::RearmWord(DcStrandedDecision::Rearm::MemberFight)) == "a member's fight",
          "the re-arm word");

    std::cout << "dc-stranded-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
