/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCRUNROWRULES_H
#define _PLAYERBOT_DCRUNROWRULES_H

#include <cstdint>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcRezDecision.h"

// The game-free half of the run's DungeonRun rows (the world log's `DungeonRun` type, written through
// mod-playerbots' EventLog::DungeonRun; hub `.claude/docs/world-log.md`): which word a run's end writes, which kind a
// wipe names, the run's minutes and a boss row's index. The writers (DcOnAction, DisableDungeonClear, the death
// funnel, the encounter hook) only gather the facts; the words are decided here, pinned by
// tests/dc-run-rows-selftest.cpp.
namespace DcRunRowRules
{
    // How a DisableDungeonClear call ends the run. None: the run is not over (it moved to another tank of the
    // party, which carries it on), so no end row.
    enum class End : uint8_t
    {
        None,
        Done,       // every boss of the run's roster is down
        Failed,     // a death the run could not recover from, or a scripted event lost
        WipedOut,   // the whole party died
        Abandoned,  // `dc off`, the party left the dungeon, a harness teardown
        Stuck,      // a raid gave up every boss that was left (DcWipeRules, *A raid's tries*)
    };

    // The cause an abandoned or failed end names after its word (dungeons-2 WE1): one token, so the hub splits word
    // and detail at the space. Abandoned: the owner left the run's map alive (left_map), `dc off` (dc_off), `dc skip`
    // of the last boss (skipped), the `.dc test` harness's teardown (test_teardown), the `.dc lab` job (lab), a raid's
    // purpose that ended (its end's word: deadline, too_few, never_in). Failed:
    // an event step that failed twice (stuck_event), a scripted event lost (event_failed), the leader could not return
    // to the dungeon after dying while others were inside (no_way_back; with nobody inside it is a wipe, WF.13), a
    // member is not coming back and too few are left to go on (short_handed, DcWipeRules::PartyAnswer); the
    // death funnel names its own (DeathCause). `unnamed` is no caller's: the
    // fallback DisableDungeonClear logs as an error.
    inline constexpr char kCauseLeftMap[] = "left_map";
    inline constexpr char kCauseDcOff[] = "dc_off";
    inline constexpr char kCauseSkipped[] = "skipped";
    inline constexpr char kCauseTestTeardown[] = "test_teardown";
    inline constexpr char kCauseLab[] = "lab";
    inline constexpr char kCauseStuckEvent[] = "stuck_event";
    inline constexpr char kCauseStuckDoor[] = "stuck_door";
    inline constexpr char kCauseStuckWay[] = "stuck_way";
    inline constexpr char kCauseStill[] = "still";  // no sign of progress for a bound (DcStillRules)
    inline constexpr char kCauseEventFailed[] = "event_failed";
    inline constexpr char kCauseNoWayBack[] = "no_way_back";
    inline constexpr char kCauseShortHanded[] = "short_handed";
    inline constexpr char kCausePerson[] = "person";  // the party's person ended it, or was gone for too long
    inline constexpr char kCauseUnnamed[] = "unnamed";

    // The end row's word, nullptr for End::None (no row).
    inline char const* EndWord(End end)
    {
        switch (end)
        {
            case End::Done:
                return "end done";
            case End::Failed:
                return "end failed";
            case End::WipedOut:
                return "end wiped_out";
            case End::Abandoned:
                return "end abandoned";
            case End::Stuck:
                return "end stuck";
            default:
                return nullptr;
        }
    }

    // An abandoned or failed end names its cause; done and wiped out say all in their word, None writes no row.
    inline bool NeedsCause(End end) { return end == End::Abandoned || end == End::Failed; }

    // The end row's whole src: the word, and for an end that needs one its cause (`end abandoned left_map`, `end
    // failed stuck_event`); a missing cause writes `unnamed`. Another end's cause is not written (`end wiped_out`
    // stays as it is). Empty for End::None (no row).
    inline std::string EndRowWord(End end, char const* cause)
    {
        char const* const word = EndWord(end);
        if (!word)
            return {};
        std::string row = word;
        if (NeedsCause(end))
        {
            row += ' ';
            row += cause && *cause ? cause : kCauseUnnamed;
        }
        return row;
    }

    // What a run's end tells the party's dungeon purpose (dungeons WD5c, through mod-playerbots'
    // GroupPurposeMgr::QueueRunEnd): all cleared is done; a failure or a wipe that ends the run (the second at the
    // same place, or no way back; never the first, retried one) fails it, and so does an abandoned run (dungeons-2
    // WE.5: switched off, skipped to its end or left), whose purpose then ends once the members are out, so a stop
    // saves no run of it to end again. Only None tells it nothing: the run moved to another tank.
    enum class RunOutcome : uint8_t
    {
        None,
        Done,
        Failed,
        Stuck,  // a raid's (QueueRunStuck)
    };

    inline RunOutcome OutcomeOf(End end)
    {
        switch (end)
        {
            case End::Done:
                return RunOutcome::Done;
            case End::Failed:
            case End::WipedOut:
            case End::Abandoned:
                return RunOutcome::Failed;
            case End::Stuck:
                return RunOutcome::Stuck;
            default:
                return RunOutcome::None;
        }
    }

    // The death funnel's end: a wipe ends the run wiped out, every other death it gives up on fails it.
    inline End EndOfDeath(DcRezDecision::Reason reason)
    {
        return reason == DcRezDecision::Reason::Wipe ? End::WipedOut : End::Failed;
    }

    // The wipe row's word for the death funnel's reason: the whole party (all), nobody alive who can resurrect
    // (no_rezzer), the resurrection clock ran out (rez_timeout), any other death the run stops on (death).
    inline char const* WipeWord(DcRezDecision::Reason reason)
    {
        switch (reason)
        {
            case DcRezDecision::Reason::Wipe:
                return "wipe all";
            case DcRezDecision::Reason::NoRezzer:
            case DcRezDecision::Reason::NoRezzerInFight:
                return "wipe no_rezzer";
            case DcRezDecision::Reason::TimedOut:
                return "wipe rez_timeout";
            default:
                return "wipe death";
        }
    }

    // The cause of the death funnel's end (dungeons-2 WE1): the wipe row's kind (all, no_rezzer, rez_timeout, death).
    // A wipe's end is wiped out and writes no cause.
    inline char const* DeathCause(DcRezDecision::Reason reason) { return WipeWord(reason) + 5; }

    // What the driver puts on a bot without the bot doing it: an item, a revive, or a teleport by its cause. Every
    // such site writes one row (DcGrantRow.h), so a run's handouts can be counted.
    enum class Grant : uint8_t
    {
        Item,        // an item added to the bags
        Revive,      // a resurrection no member cast
        TpStranded,  // a member left out of range, brought to the tank
        TpGap,       // a follower brought across a gap the leader crossed
        TpParty,     // the leader, moved on by a scripted party relocation
        TpSettle,    // set down on a landing after a fall or a dismount
        TpFall,      // a fall on a scripted crossing: back to its start or on to its end
        TpWipe,      // the raid regroup at the entrance after a wipe
        TpSeat,      // put on a seat at a scripted board
        Room,        // an item destroyed to make room for an item grant (dungeons WE14, WF12b)
    };

    // The grant row's word.
    inline char const* GrantWord(Grant grant)
    {
        switch (grant)
        {
            case Grant::Item:
                return "grant item";
            case Grant::Revive:
                return "grant revive";
            case Grant::TpStranded:
                return "grant tp_stranded";
            case Grant::TpGap:
                return "grant tp_gap";
            case Grant::TpParty:
                return "grant tp_party";
            case Grant::TpSettle:
                return "grant tp_settle";
            case Grant::TpFall:
                return "grant tp_fall";
            case Grant::TpWipe:
                return "grant tp_wipe";
            case Grant::Room:
                return "grant room";
            default:
                return "grant tp_seat";
        }
    }

    // What kept the run from going on (plan section 3.2's `stuck` row): an event step that failed after its retry
    // (dungeons WD18, DcEventStallRules); a member's combat force-cleared again and again at one point (dungeons WD17,
    // DcStuckCombatRules). The row's amount is the run's place.
    enum class Stuck : uint8_t
    {
        Event,
        Combat,
        Held,  // the wait for rest while a creature nobody can reach held the party ran out (DcNoFightRules)
        Door,  // a shut door stopped a party of bots past its clock (dungeons WJ22, DcStandRules)
        Way,   // no way to the next boss past its clock (dungeons WJ24, DcStandRules)
        Still, // no sign of progress for a bound, whatever held it (dungeons DN20, DcStillRules)
    };

    // The stuck row's word.
    inline char const* StuckWord(Stuck stuck)
    {
        if (stuck == Stuck::Door)
            return "stuck door";
        if (stuck == Stuck::Way)
            return "stuck way";
        if (stuck == Stuck::Still)
            return "stuck still";
        return stuck == Stuck::Combat ? "stuck combat" : stuck == Stuck::Held ? "stuck held" : "stuck event";
    }

    // The stuck row's whole src: an event's carries the failing attempt's reason word (dungeons WE14,
    // DcEventStallRules::ReasonWord): `stuck event cast_started`; no reason, the bare word. A door's carries the
    // door's entry (dungeons WJ22): `stuck door <entry>`. `stuck combat` stays.
    inline std::string StuckRowWord(Stuck stuck, char const* reason)
    {
        std::string row = StuckWord(stuck);
        if ((stuck == Stuck::Event || stuck == Stuck::Door) && reason && *reason)
        {
            row += ' ';
            row += reason;
        }
        return row;
    }

    // A run with a person stood for a bound: its leader said so in party chat (dungeons DN20); index the run's place,
    // value the bounds since the last sign of progress.
    inline constexpr char const* kToldStill = "told still";

    // On a leaving member: it let go of a fight in which nobody struck it (DcExitRules::LetsGo); value its attackers.
    inline constexpr char const* kLetGo = "let_go";

    // The section fixture's row (dungeons WD32, test only): a drive of an earlier scripted event failed at a step,
    // so the party does not start; index the event's id, value the step's index.
    inline constexpr char const* kFixtureFailed = "fixture failed";

    // A run's whole minutes, rounded, from its start stamp to now (getMSTime values; the difference wraps like
    // getMSTimeDiff). 0 when the start is unknown (stamp 0).
    inline uint32_t Minutes(uint32_t startMs, uint32_t nowMs)
    {
        if (startMs == 0)
            return 0;
        uint32_t const elapsed = nowMs - startMs;
        return static_cast<uint32_t>((static_cast<uint64_t>(elapsed) + 30000u) / 60000u);
    }

    // A boss row's index: the bosses of the run's part of the instance that are down (the bits of the instance's
    // completed-encounter mask, within the run wing's mask when it has one), at most the roster's size when known.
    inline uint32_t BossIndex(uint32_t completedMask, uint32_t wingMask, uint32_t rosterSize)
    {
        uint32_t mask = wingMask ? (completedMask & wingMask) : completedMask;
        uint32_t down = 0;
        for (; mask; mask &= mask - 1)
            ++down;
        return (rosterSize && down > rosterSize) ? rosterSize : down;
    }

    // A fight of the run's party (dungeons WD9d, plan section 3.8.2 choice 1: a stop's limit is read from the fight
    // lengths): from the first look that finds a member in combat to the first that finds none, a wipe included. It
    // names the dungeon boss a member fought, else the first creature one fought (0: none seen). Kept on the run
    // owner's DcRunState, cleared with the run.
    struct Fight
    {
        uint32_t sinceMs = 0;  // getMSTime() of the first look in combat; 0: no fight
        uint32_t entry = 0;
        bool boss = false;
    };

    // The row of a fight that ended: `fight boss` or `fight pull`, the creature's entry, the whole seconds
    struct FightRow
    {
        char const* word = nullptr;
        uint32_t entry = 0;
        uint32_t seconds = 0;
    };

    // One look at the party: `inCombat` a member on the run's map is in combat, `victimEntry` a creature one of them
    // fights (0: none), `victimBoss` it is a dungeon boss. True when this look ends the fight; `row` then holds its
    // row and the fight is cleared. Seconds wrap like getMSTimeDiff.
    inline bool ObserveFight(Fight& fight, uint32_t nowMs, bool inCombat, uint32_t victimEntry, bool victimBoss,
                             FightRow& row)
    {
        if (inCombat)
        {
            if (!fight.sinceMs)
                fight = Fight{nowMs ? nowMs : 1u, 0, false};
            // A boss names the fight for good; before one, the first creature seen does
            if (victimEntry && !fight.boss && (victimBoss || !fight.entry))
            {
                fight.entry = victimEntry;
                fight.boss = victimBoss;
            }
            return false;
        }
        if (!fight.sinceMs)
            return false;

        row = FightRow{fight.boss ? "fight boss" : "fight pull", fight.entry, (nowMs - fight.sinceMs) / 1000u};
        fight = Fight{};
        return true;
    }
}

#endif
