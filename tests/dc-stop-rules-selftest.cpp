/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of a run's progress across a server stop (src/Ai/Dungeon/DungeonClear/Util/DcStopRules.h,
// dungeons WD9d): every carried field survives the export and its parse, a foreign version or a damaged text is
// refused, the redo drop takes only the flagged marks, and empty sets round-trip. Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcStopRules.h"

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

bool Same(DcStopRules::Progress const& a, DcStopRules::Progress const& b)
{
    return a.passed == b.passed && a.skipped == b.skipped && a.seenBosses == b.seenBosses &&
           a.seenDueEvents == b.seenDueEvents && a.stickyBoss == b.stickyBoss && a.wipePoint == b.wipePoint &&
           a.wipes == b.wipes && a.elapsedSeconds == b.elapsedSeconds &&
           std::equal(a.raidTries.begin(), a.raidTries.end(), b.raidTries.begin(), b.raidTries.end(),
                      [](DcWipeRules::BossTries const& x, DcWipeRules::BossTries const& y)
                      {
                          return x.boss == y.boss && x.tries == y.tries && x.flat == y.flat &&
                                 x.bestLeftPct == y.bestLeftPct && x.givenUp == y.givenUp;
                      });
}
}  // namespace

int main()
{
    using DcStopRules::Progress;
    uint8_t const v = DcStopRules::VERSION;
    Check(v != 0, "the version is not 0 (0 means no driver)");

    // Round trip of every carried field, sets given sorted.
    Progress full;
    full.passed = {7, 4294967295u, 0x7F000003u};
    full.skipped = {12};
    full.seenBosses = {3, 9};
    full.seenDueEvents = {2130706433u};
    full.stickyBoss = 3974;
    full.wipePoint = 2;
    full.wipes = 1;
    full.elapsedSeconds = 1834;
    full.raidTries = {{12118, 4, 1, 35, true}, {11982, 2, 0, 80, false}, {0, 1, 0, 100, false}};
    Progress sorted = full;
    std::sort(sorted.passed.begin(), sorted.passed.end());
    std::string const text = DcStopRules::Export(full);
    Progress back;
    Check(DcStopRules::Parse(text, v, back), "the full progress parses: " + text);
    Check(Same(back, sorted), "every carried field comes back");
    Check(text.find(' ') == std::string::npos && !text.empty(), "one line, no blanks");

    // Sets are written sorted and without repeats; the round trip is stable.
    Progress repeats;
    repeats.passed = {5, 1, 5, 3};
    Progress repeatsBack;
    Check(DcStopRules::Parse(DcStopRules::Export(repeats), v, repeatsBack), "repeats parse");
    Check(repeatsBack.passed == std::vector<uint32_t>({1, 3, 5}), "a set comes back sorted, once each");
    Check(DcStopRules::Export(repeatsBack) == DcStopRules::Export(repeats), "export is stable");

    // Empty sets and zero scalars: a fresh run's progress is still a readable text.
    Progress empty;
    std::string const emptyText = DcStopRules::Export(empty);
    Progress emptyBack;
    emptyBack.passed = {1};
    emptyBack.wipes = 9;
    Check(!emptyText.empty(), "an empty progress still writes a text");
    Check(DcStopRules::Parse(emptyText, v, emptyBack), "the empty progress parses: " + emptyText);
    Check(Same(emptyBack, empty), "the empty progress comes back empty");

    // A foreign version, an empty text and damaged texts are refused.
    Progress refused;
    Check(!DcStopRules::Parse(text, 0, refused), "version 0 (no driver at the save) is refused");
    Check(!DcStopRules::Parse(text, static_cast<uint8_t>(v + 1), refused), "a later version is refused");
    Check(!DcStopRules::Parse("", v, refused), "an empty text is refused");
    Check(!DcStopRules::Parse("p:1|s:|b:|e:|k:0|w:0,0|t:0", v, refused), "a missing field is refused");
    Check(!DcStopRules::Parse(emptyText + "|x:", v, refused), "an extra field is refused");
    Check(!DcStopRules::Parse("s:|p:|b:|e:|k:0|w:0,0|t:0|r:", v, refused), "fields out of order are refused");
    Check(!DcStopRules::Parse("p:1,,2|s:|b:|e:|k:0|w:0,0|t:0|r:", v, refused), "an empty number is refused");
    Check(!DcStopRules::Parse("p:1,-2|s:|b:|e:|k:0|w:0,0|t:0|r:", v, refused), "a sign is refused");
    Check(!DcStopRules::Parse("p:4294967296|s:|b:|e:|k:0|w:0,0|t:0|r:", v, refused), "an overflow is refused");
    Check(!DcStopRules::Parse("p:|s:|b:|e:|k:|w:0,0|t:0|r:", v, refused), "a missing scalar is refused");
    Check(!DcStopRules::Parse("p:|s:|b:|e:|k:0|w:0|t:0|r:", v, refused), "a wipe count without its place is refused");
    Check(!DcStopRules::Parse("p:|s:|b:|e:|k:0,1|w:0,0|t:0|r:", v, refused), "two sticky bosses are refused");
    Check(DcStopRules::Parse("p:|s:|b:|e:|k:0|w:0,0|t:0|r:5,1,0,90,0", v, refused) && refused.raidTries.size() == 1,
          "a raid's tries parse");
    Check(!DcStopRules::Parse("p:|s:|b:|e:|k:0|w:0,0|t:0|r:5,1,0,90", v, refused), "tries cut short are refused");
    Check(!DcStopRules::Parse("p:|s:|b:|e:|k:0|w:0,0|t:0|r:5,1,0,90,2", v, refused), "no third answer to given up");

    // The count goes on where it stood: the boss given up stays given up, the other one has its tries behind it.
    std::vector<DcWipeRules::BossTries> tries = back.raidTries;
    uint32_t number = 0;
    Check(DcWipeRules::AnyGivenUp(tries) &&
              DcWipeRules::OnRaidWipe(tries, 11982, 70, false, number) == DcWipeRules::RaidNext::TryAgain &&
              number == 3 &&
              DcWipeRules::OnRaidWipe(tries, 11982, 60, false, number) == DcWipeRules::RaidNext::NextBoss &&
              number == 4,
          "the bound on the tries holds across the stop");

    // The redo drop: the flagged step's passed mark and its skip go, every other mark stays.
    Progress redo;
    redo.passed = {10, 20, 30};
    redo.skipped = {20, 40};
    redo.seenBosses = {20};
    redo.seenDueEvents = {20};
    redo.stickyBoss = 20;
    redo.wipePoint = 1;
    redo.wipes = 1;
    redo.elapsedSeconds = 99;
    DcStopRules::DropRedo(redo, {20});
    Check(redo.passed == std::vector<uint32_t>({10, 30}), "redo: the flagged passed mark goes, the others stay");
    Check(redo.skipped == std::vector<uint32_t>({40}), "redo: a skip of the flagged step goes too");
    Check(redo.seenBosses == std::vector<uint32_t>({20}) && redo.seenDueEvents == std::vector<uint32_t>({20}) &&
              redo.stickyBoss == 20 && redo.wipePoint == 1 && redo.wipes == 1 && redo.elapsedSeconds == 99,
          "redo: seen sets, sticky boss, wipe count and time are carried untouched");
    Progress noRedo = full;
    DcStopRules::DropRedo(noRedo, {});
    Check(Same(noRedo, full), "redo: no flagged step drops nothing");
    Progress notPassed;
    notPassed.passed = {1};
    DcStopRules::DropRedo(notPassed, {2});
    Check(notPassed.passed == std::vector<uint32_t>({1}), "redo: a flagged step not yet passed changes nothing");

    // The resumed start stamp: the elapsed seconds before now, wrapping like getMSTimeDiff, never 0.
    Check(DcStopRules::StartStamp(900000, 600) == 300000, "600 s before 900 s");
    Check(DcStopRules::StartStamp(60000, 0) == 60000, "nothing elapsed: now");
    Check(DcStopRules::StartStamp(5000, 5) == 1, "a start at 0 ms stamps 1");
    uint32_t const wrapped = DcStopRules::StartStamp(30000, 1500);
    Check(static_cast<uint32_t>(30000u - wrapped) == 1500000u, "a run older than the server's clock wraps");

    std::cout << "dc-stop-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
