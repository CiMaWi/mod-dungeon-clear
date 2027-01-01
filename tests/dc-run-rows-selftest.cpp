/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the run's DungeonRun row rules (src/Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h, dungeons
// WD1b, WD1c): the end words, the death funnel's end and wipe kind, the grant words, the run's minutes and a boss
// row's index. Run by the
// hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcLeftBehindRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h"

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
    using DcRunRowRules::End;
    using DcRunRowRules::Grant;
    using Reason = DcRezDecision::Reason;

    // End words: the four of world-log.md's DungeonRun row; a moved run writes none.
    Check(Same(DcRunRowRules::EndWord(End::Done), "end done"), "Done -> end done");
    Check(Same(DcRunRowRules::EndWord(End::Failed), "end failed"), "Failed -> end failed");
    Check(Same(DcRunRowRules::EndWord(End::WipedOut), "end wiped_out"), "WipedOut -> end wiped_out");
    Check(Same(DcRunRowRules::EndWord(End::Abandoned), "end abandoned"), "Abandoned -> end abandoned");
    Check(Same(DcRunRowRules::EndWord(End::Stuck), "end stuck") && !DcRunRowRules::NeedsCause(End::Stuck),
          "Stuck -> end stuck, no cause");
    Check(DcRunRowRules::EndWord(End::None) == nullptr, "None -> no row");

    // Every end names its cause (dungeons-2 WE1): abandoned and failed ends after their word, one token each.
    Check(DcRunRowRules::NeedsCause(End::Abandoned) && DcRunRowRules::NeedsCause(End::Failed),
          "abandoned and failed need a cause");
    Check(!DcRunRowRules::NeedsCause(End::Done) && !DcRunRowRules::NeedsCause(End::WipedOut) &&
              !DcRunRowRules::NeedsCause(End::None),
          "done, wiped out and none need none");
    char const* const causes[] = {
        DcRunRowRules::kCauseLeftMap,      DcRunRowRules::kCauseDcOff,     DcRunRowRules::kCauseSkipped,
        DcRunRowRules::kCauseTestTeardown, DcRunRowRules::kCauseLab,       DcRunRowRules::kCauseStuckEvent,
        DcRunRowRules::kCauseEventFailed,  DcRunRowRules::kCauseNoWayBack, DcRunRowRules::kCausePerson,
        DcRunRowRules::kCauseUnnamed};
    for (char const* cause : causes)
    {
        std::string const c = cause;
        Check(!c.empty() && c.find(' ') == std::string::npos, "one token: " + c);
    }
    Check(DcRunRowRules::EndRowWord(End::Abandoned, "left_map") == "end abandoned left_map", "end abandoned left_map");
    Check(DcRunRowRules::EndRowWord(End::Abandoned, "dc_off") == "end abandoned dc_off", "end abandoned dc_off");
    Check(DcRunRowRules::EndRowWord(End::Abandoned, "skipped") == "end abandoned skipped", "end abandoned skipped");
    Check(DcRunRowRules::EndRowWord(End::Abandoned, "test_teardown") == "end abandoned test_teardown",
          "end abandoned test_teardown");
    Check(DcRunRowRules::EndRowWord(End::Abandoned, "lab") == "end abandoned lab", "end abandoned lab");
    Check(DcRunRowRules::EndRowWord(End::Failed, "stuck_event") == "end failed stuck_event", "end failed stuck_event");
    Check(DcRunRowRules::EndRowWord(End::Done, nullptr) == "end done", "end done keeps its word");
    Check(DcRunRowRules::EndRowWord(End::WipedOut, nullptr) == "end wiped_out", "end wiped_out keeps its word");
    Check(DcRunRowRules::EndRowWord(End::WipedOut, "all") == "end wiped_out", "a wipe's cause is not written");
    Check(DcRunRowRules::EndRowWord(End::None, nullptr).empty(), "None -> no row word");
    Check(DcRunRowRules::EndRowWord(End::Abandoned, nullptr) == "end abandoned unnamed" &&
              DcRunRowRules::EndRowWord(End::Failed, "") == "end failed unnamed",
          "a missing cause is named unnamed, never a bare word");

    // The death funnel's cause: the wipe row's kind, one token.
    for (Reason r : {Reason::Wipe, Reason::NoRezzer, Reason::NoRezzerInFight, Reason::TimedOut, Reason::Disabled,
                     Reason::NoDeaths})
    {
        std::string const cause = DcRunRowRules::DeathCause(r);
        Check(!cause.empty() && cause.find(' ') == std::string::npos &&
                  std::string(DcRunRowRules::WipeWord(r)) == "wipe " + cause,
              "death cause is the wipe kind: " + cause);
    }
    Check(Same(DcRunRowRules::DeathCause(Reason::NoRezzer), "no_rezzer") &&
              Same(DcRunRowRules::DeathCause(Reason::TimedOut), "rez_timeout") &&
              Same(DcRunRowRules::DeathCause(Reason::Disabled), "death"),
          "death causes no_rezzer, rez_timeout, death");

    // Every DisableDungeonClear call of the module with its end and cause (the grep's list, dungeons-2 WE1): an end
    // that needs a cause has one, and no abandoned end writes the bare word.
    struct EndCaller
    {
        char const* caller;
        End end;
        char const* cause;
    };
    EndCaller const callers[] = {
        {"DcStrategyGate: the owner left the map", End::Abandoned, DcRunRowRules::kCauseLeftMap},
        {"DungeonClearChatActions: dc off", End::Abandoned, DcRunRowRules::kCauseDcOff},
        {"DungeonClearChatActions: dc skip of the last boss", End::Abandoned, DcRunRowRules::kCauseSkipped},
        {"DungeonClearChatActions: moved to another tank", End::None, nullptr},
        {"DcTestRunJob: test run teardown", End::Abandoned, DcRunRowRules::kCauseTestTeardown},
        {"DcLabJob: lab restage", End::Abandoned, DcRunRowRules::kCauseLab},
        {"DcLabJob: lab run scored", End::Abandoned, DcRunRowRules::kCauseLab},
        {"DcLabJob: lab run abandoned", End::Abandoned, DcRunRowRules::kCauseLab},
        {"DcRunStop: the person gave it up", End::Abandoned, DcRunRowRules::kCausePerson},
        {"DcRunStop: the last boss behind the person", End::Done, nullptr},
        {"DcEngageActions: event stuck twice", End::Failed, DcRunRowRules::kCauseStuckEvent},
        {"DcEngageActions: death funnel, no rezzer", DcRunRowRules::EndOfDeath(Reason::NoRezzer),
         DcRunRowRules::DeathCause(Reason::NoRezzer)},
        {"DcEngageActions: death funnel, wipe", DcRunRowRules::EndOfDeath(Reason::Wipe),
         DcRunRowRules::DeathCause(Reason::Wipe)},
        {"DcEngageActions: wiped and left together", End::WipedOut, nullptr},
        {"DcEngageActions: all cleared", End::Done, nullptr},
        {"DcEngageActions: a raid gave up the bosses left", End::Stuck, nullptr},
        {"DcRunStop: a raid's evening is over", End::Abandoned, "deadline"},
        {"DcWipeActions: wiped twice (owner)", End::WipedOut, nullptr},
        {"DcWipeActions: no way back after the wipe", End::WipedOut, nullptr},
        {"DcWipeActions: no way back after dying", End::Failed, DcRunRowRules::kCauseNoWayBack},
        {"DcWipeActions: wiped twice", End::WipedOut, nullptr},
        {"DcWipeActions: the wipe hold ends", End::WipedOut, nullptr},
        {"BlackMorassDriver: the event failed", End::Failed, DcRunRowRules::kCauseEventFailed},
    };
    for (EndCaller const& c : callers)
    {
        std::string const word = DcRunRowRules::EndRowWord(c.end, c.cause);
        Check(!DcRunRowRules::NeedsCause(c.end) || (c.cause && *c.cause), std::string("names a cause: ") + c.caller);
        Check(word.find("unnamed") == std::string::npos && word != "end abandoned" && word != "end failed",
              std::string("no bare end word: ") + c.caller + " -> " + word);
    }

    // The death funnel: a wipe is wiped out, every other reason it stops on fails the run.
    Check(DcRunRowRules::EndOfDeath(Reason::Wipe) == End::WipedOut, "wipe -> wiped out");
    Check(DcRunRowRules::EndOfDeath(Reason::NoRezzer) == End::Failed, "no rezzer -> failed");
    Check(DcRunRowRules::EndOfDeath(Reason::TimedOut) == End::Failed, "timed out -> failed");
    Check(DcRunRowRules::EndOfDeath(Reason::Disabled) == End::Failed, "feature off -> failed");
    Check(Same(DcRunRowRules::WipeWord(Reason::Wipe), "wipe all"), "wipe kind all");
    Check(Same(DcRunRowRules::WipeWord(Reason::NoRezzer), "wipe no_rezzer"), "wipe kind no_rezzer");
    Check(Same(DcRunRowRules::WipeWord(Reason::NoRezzerInFight), "wipe no_rezzer"), "in fight is no_rezzer too");
    Check(Same(DcRunRowRules::WipeWord(Reason::TimedOut), "wipe rez_timeout"), "wipe kind rez_timeout");
    Check(Same(DcRunRowRules::WipeWord(Reason::Disabled), "wipe death"), "wipe kind death");
    // Every word is "wipe <kind>": one space, so the hub splits word and detail.
    for (Reason r : {Reason::Wipe, Reason::NoRezzer, Reason::TimedOut, Reason::Disabled, Reason::NoDeaths})
    {
        std::string const w = DcRunRowRules::WipeWord(r);
        Check(w.rfind("wipe ", 0) == 0 && w.find(' ', 5) == std::string::npos, "one detail word: " + w);
    }

    // The dungeon purpose's outcome (WD5c): all cleared is done, a run-ending failure or wipe fails, and so does an
    // abandoned run (dungeons-2 WE.5); a run moved to another tank says nothing.
    using DcRunRowRules::RunOutcome;
    Check(DcRunRowRules::OutcomeOf(End::Done) == RunOutcome::Done, "outcome: all cleared -> done");
    Check(DcRunRowRules::OutcomeOf(End::Failed) == RunOutcome::Failed, "outcome: failed -> failed");
    Check(DcRunRowRules::OutcomeOf(End::WipedOut) == RunOutcome::Failed, "outcome: wiped out -> failed");
    Check(DcRunRowRules::OutcomeOf(End::Abandoned) == RunOutcome::Failed, "outcome: abandoned -> failed (WE.5)");
    Check(DcRunRowRules::OutcomeOf(End::Stuck) == RunOutcome::Stuck, "outcome: stuck -> stuck");
    Check(DcRunRowRules::OutcomeOf(End::None) == RunOutcome::None, "outcome: moved to another tank -> nothing");
    Check(DcRunRowRules::OutcomeOf(DcRunRowRules::EndOfDeath(Reason::Wipe)) == RunOutcome::Failed &&
              DcRunRowRules::OutcomeOf(DcRunRowRules::EndOfDeath(Reason::TimedOut)) == RunOutcome::Failed,
          "outcome: every death the funnel ends on fails the purpose");

    // Grant words: one per kind of handout, each "grant <kind>".
    Check(Same(DcRunRowRules::GrantWord(Grant::Item), "grant item"), "grant item");
    Check(Same(DcRunRowRules::GrantWord(Grant::Revive), "grant revive"), "grant revive");
    Check(Same(DcRunRowRules::GrantWord(Grant::TpStranded), "grant tp_stranded"), "grant tp_stranded");
    Check(Same(DcRunRowRules::GrantWord(Grant::TpGap), "grant tp_gap"), "grant tp_gap");
    Check(Same(DcRunRowRules::GrantWord(Grant::TpParty), "grant tp_party"), "grant tp_party");
    Check(Same(DcRunRowRules::GrantWord(Grant::TpSettle), "grant tp_settle"), "grant tp_settle");
    Check(Same(DcRunRowRules::GrantWord(Grant::TpFall), "grant tp_fall"), "grant tp_fall");
    Check(Same(DcRunRowRules::GrantWord(Grant::TpWipe), "grant tp_wipe"), "grant tp_wipe");
    Check(Same(DcRunRowRules::GrantWord(Grant::TpSeat), "grant tp_seat"), "grant tp_seat");
    // dungeons WE14: a bag item destroyed to make room for a grant.
    Check(Same(DcRunRowRules::GrantWord(Grant::Room), "grant room"), "grant room");

    // The stuck row (dungeons WD18): an event step that failed after its retry.
    Check(Same(DcRunRowRules::StuckWord(DcRunRowRules::Stuck::Event), "stuck event"), "stuck event");
    Check(Same(DcRunRowRules::kFixtureFailed, "fixture failed"), "fixture failed");
    // ... with the failing attempt's reason word (dungeons WE14): `stuck event <reason>`; no reason, the bare word.
    Check(DcRunRowRules::StuckRowWord(DcRunRowRules::Stuck::Event, "cast_started") == "stuck event cast_started",
          "stuck event with its reason");
    Check(DcRunRowRules::StuckRowWord(DcRunRowRules::Stuck::Event, nullptr) == "stuck event", "stuck event, no reason");
    Check(DcRunRowRules::StuckRowWord(DcRunRowRules::Stuck::Event, "") == "stuck event", "stuck event, empty reason");
    Check(DcRunRowRules::StuckRowWord(DcRunRowRules::Stuck::Combat, "timeout") == "stuck combat",
          "stuck combat names no event reason");
    // And a combat force-cleared again and again at one point (dungeons WD17).
    Check(Same(DcRunRowRules::StuckWord(DcRunRowRules::Stuck::Combat), "stuck combat"), "stuck combat");
    Check(Same(DcRunRowRules::StuckWord(DcRunRowRules::Stuck::Held), "stuck held"), "stuck held");
    Check(DcRunRowRules::StuckRowWord(DcRunRowRules::Stuck::Door, "18971") == "stuck door 18971", "stuck door");
    Check(DcRunRowRules::StuckRowWord(DcRunRowRules::Stuck::Way, nullptr) == "stuck way", "stuck way");
    Check(DcRunRowRules::StuckRowWord(DcRunRowRules::Stuck::Still, "timeout") == "stuck still", "stuck still: bare");
    Check(DcRunRowRules::EndRowWord(End::Failed, DcRunRowRules::kCauseStill) == "end failed still",
          "no progress -> end failed still");
    // How the leader's wait on a member left behind ended (dungeons WD20, world-log.md's `left behind <how>`).
    Check(Same(DcLeftBehindRules::EndWord(DcLeftBehindRules::End::Resumed), "left behind resumed"),
          "left behind resumed");
    Check(Same(DcLeftBehindRules::EndWord(DcLeftBehindRules::End::WalkedBack), "left behind walked_back"),
          "left behind walked_back");
    Check(Same(DcLeftBehindRules::EndWord(DcLeftBehindRules::End::Bound), "left behind bound"), "left behind bound");

    // Minutes: rounded, 0 for an unknown start, across getMSTime's wrap.
    Check(DcRunRowRules::Minutes(0, 600000) == 0, "unknown start -> 0");
    Check(DcRunRowRules::Minutes(1000, 1000) == 0, "same moment -> 0");
    Check(DcRunRowRules::Minutes(1000, 1000 + 29999) == 0, "29.999 s -> 0");
    Check(DcRunRowRules::Minutes(1000, 1000 + 30000) == 1, "30 s rounds up to 1");
    Check(DcRunRowRules::Minutes(1000, 1000 + 25 * 60000) == 25, "25 minutes");
    Check(DcRunRowRules::Minutes(0xFFFFFFFFu - 60000u, 60000u) == 2, "wraps like getMSTimeDiff");

    // Boss index: the bits down, within the wing's mask when it has one, at most the roster.
    Check(DcRunRowRules::BossIndex(0, 0, 5) == 0, "none down");
    Check(DcRunRowRules::BossIndex(0x1, 0, 5) == 1, "first down");
    Check(DcRunRowRules::BossIndex(0x16, 0, 5) == 3, "three bits anywhere");
    Check(DcRunRowRules::BossIndex(0x16, 0x6, 3) == 2, "the other wing's bit does not count");
    Check(DcRunRowRules::BossIndex(0xFF, 0, 5) == 5, "an unlisted encounter's bit: at most the roster");
    Check(DcRunRowRules::BossIndex(0xFF, 0, 0) == 8, "unknown roster: every bit");

    // Fight rows: a pull names its first creature, a boss seen later names the fight, a quiet look ends it.
    {
        DcRunRowRules::Fight fight;
        DcRunRowRules::FightRow row;
        Check(!DcRunRowRules::ObserveFight(fight, 1000, false, 0, false, row), "no fight, no row");
        Check(!DcRunRowRules::ObserveFight(fight, 1000, true, 0, false, row) && fight.sinceMs == 1000,
              "first look in combat stamps the fight");
        DcRunRowRules::ObserveFight(fight, 1500, true, 4001, false, row);
        DcRunRowRules::ObserveFight(fight, 2000, true, 4002, false, row);
        Check(fight.entry == 4001 && !fight.boss, "the first creature seen names a pull");
        Check(DcRunRowRules::ObserveFight(fight, 1000 + 42999, false, 0, false, row), "quiet look ends the fight");
        Check(Same(row.word, "fight pull") && row.entry == 4001 && row.seconds == 42, "pull row, whole seconds");
        Check(fight.sinceMs == 0 && fight.entry == 0, "the ended fight is cleared");

        DcRunRowRules::ObserveFight(fight, 5000, true, 4001, false, row);
        DcRunRowRules::ObserveFight(fight, 6000, true, 3654, true, row);
        DcRunRowRules::ObserveFight(fight, 7000, true, 4002, false, row);
        DcRunRowRules::ObserveFight(fight, 8000, true, 3655, true, row);
        Check(fight.entry == 3654 && fight.boss, "the first boss seen names the fight for good");
        Check(DcRunRowRules::ObserveFight(fight, 95000, false, 0, false, row) && Same(row.word, "fight boss") &&
                  row.entry == 3654 && row.seconds == 90,
              "boss row");

        DcRunRowRules::ObserveFight(fight, 0, true, 0, false, row);
        Check(fight.sinceMs == 1, "a start at 0 ms stamps 1");
        fight = DcRunRowRules::Fight{};
        DcRunRowRules::ObserveFight(fight, 0xFFFFFFFFu - 9999u, true, 0, false, row);
        Check(DcRunRowRules::ObserveFight(fight, 5000, false, 0, false, row) && row.seconds == 15 && row.entry == 0,
              "wraps like getMSTimeDiff; a fight with no creature seen is a pull of 0");
    }

    std::cout << "dc-run-rows: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
