/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the stranded-member rule's two clocks (src/Ai/Dungeon/DungeonClear/Util/DcStrandedDecision.h,
// dungeons WDL3): the no-progress clock as before (a fight in the party or a fresh stamp holds it), and the wait's own
// clock, which every wait ends by: a member out of range past twice the window is recovered however often the
// no-progress clock was re-armed meanwhile; the anchor's own fight and the end of the stray stop it; a member's fight
// far off does not. Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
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
    return m;
}

// Tank, two members close, a healer 55 yd off (the Deadmines case).
std::vector<Member> Party(float healerYards) { return {Bot(0.0f, true), Bot(5.0f), Bot(8.0f), Bot(healerYards)}; }

// The clocks as the glue keeps them over a run of ticks, one second apart; `rearm(tick)` re-arms the no-progress
// clock on that tick (a fight somewhere, a kill), `anchorFights(tick)` is the tank's own fight. Returns the tick
// (seconds) the recovery fires, -1 if it never does within `ticks`; `byBound` reports which clock fired.
template <typename Rearm, typename AnchorFights>
int Run(std::vector<Member> const& party, int ticks, Rearm rearm, AnchorFights anchorFights, bool& byBound,
        uint32_t start = 1000)
{
    uint32_t progress = start;
    uint32_t since = 0;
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
        bool const anyStray = !DcStrandedDecision::Strays(in, party).empty();
        since = DcStrandedDecision::NextStrandedSince(since, anyStray, in.anchorEngaged, now);
        in.strandedSinceMs = since;
        DcStrandedDecision::Result const r = DcStrandedDecision::Decide(in, party);
        if (r.recover)
        {
            byBound = r.byBound;
            return t;
        }
    }
    return -1;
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
    Check(Run(Party(55.0f), 1200, tankFights, tankFights, byBound) == 159 && !byBound,
          "the tank's fight: the old clock 60 s after its last tick");
    Check(Run(
              Party(55.0f), 1200, [](int t) { return t < 100 || t % 30 == 0; }, tankFights, byBound) == 220 &&
              byBound,
          "the tank's fight, then re-arms: the bound 120 s after the fight");

    // No stray, no recovery, by either clock; a member inside the spread is no stray.
    Check(Run(Party(20.0f), 1200, every30, never, byBound) == -1, "within the spread: never");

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
            if (DcStrandedDecision::IsStray(party[i], in.maxSpread, in.gateSpread))
                moved.push_back(static_cast<int>(i));
        Check(moved == std::vector<int>{2}, "waits: the move brings the stray and not the one that waits");
        Check(moved == DcStrandedDecision::Strays(in, party), "the move names whom the snapshot named");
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
