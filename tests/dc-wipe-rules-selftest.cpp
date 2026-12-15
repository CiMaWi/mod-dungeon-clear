/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the rules for a wipe in a 5-man run (src/Ai/Dungeon/DungeonClear/Util/DcWipeRules.h,
// dungeons WD3b): the first wipe at a place recovers, the second at the same place ends the run, a boss down makes a
// new place, the retry wait, the recovery's deadline and the retry row's word. Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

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
}  // namespace

int main()
{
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
    Check(DcWipeRules::OnGiveUp(false, true) == GiveUp::Healer, "a member's lone ghost gives up: spirit healer");
    Check(DcWipeRules::OnGiveUp(false, false) == GiveUp::Healer, "a member after a wipe gives up: spirit healer");
    Check(DcWipeRules::OnGiveUp(true, true) == GiveUp::EndFailed,
          "the owner's lone ghost never back, others alive: the run fails, the members leave");
    Check(DcWipeRules::OnGiveUp(true, false) == GiveUp::EndWipedOut, "the owner after a wipe gives up: wiped out");
    Check(Same(DcWipeRules::BackWord(), "back"), "back row word");

    std::cout << "dc-wipe-rules: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
