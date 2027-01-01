/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWIPERULES_H
#define _PLAYERBOT_DCWIPERULES_H

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

// The game-free half of a wipe in a 5-man run (dungeons WD3b, PLAN §3.7): the whole party is dead, its members
// release, run back as ghosts, rise at the entrance and try the place once more; a second wipe at the same place ends
// the run wiped out. A raid with a purpose does the same with its own bounds (*A raid's tries*, *A raid runs back
// too*). The writers (Action/DcWipeActions.cpp) gather the facts; the decisions are here, pinned by
// tests/dc-wipe-rules-selftest.cpp. A place ("point") is the count of the run's bosses down when the party died: no
// checkpoints exist, so the trash before the next boss is one place.
namespace DcWipeRules
{
    // === Whose party it is (groups-3 GC17) ===
    enum class Party : uint8_t
    {
        Bots,    // bots alone: they run back, try again and leave by their own rules
        Person,  // a dungeon purpose with a person: the bots run back too, and nothing starts again or ends unasked
        Other,   // a player's group without such a purpose: the stock release and the old ends
    };

    // personsDungeon: the group's purpose is a dungeon with a person (DungeonCompanyRules::Facts::withPerson). Asked
    // first, so a person that has logged out does not make its party one of bots
    inline Party PartyOf(bool allBots, bool personsDungeon)
    {
        if (personsDungeon)
            return Party::Person;
        return allBots ? Party::Bots : Party::Other;
    }

    // Whether the dead bots of a 5-man party run back in, instead of the spirit healer
    inline bool BotsRunBack(Party party) { return party != Party::Other; }

    // Whether a member counts as a bot (consolidation-5 CN.111): what it is, online or not. `selfBot`: a player's own
    // character that its AI plays. `botAccount`: it is on a random bot's account; a person's own bot is not, so it
    // counts as a person once it has logged out
    inline bool CountsAsBot(bool online, bool hasAI, bool selfBot, bool botAccount)
    {
        return online ? hasAI && !selfBot : botAccount;
    }

    // Whether a run is there for a body to come back to (`live`: DcRecord::RunHere). A person's party has its dungeon
    // without one too: before the start, and behind a person that goes first
    inline bool RunLive(Party party, bool live) { return party == Party::Person || live; }

    // Whether the regroup's hold waits for a member: beside a person only for the bots that go in. The person itself
    // is waited for by its purpose (DungeonCompanyRules::WaitsFor), and one that stays outside, or was told to wait
    // (groups-4 GD.1), never comes
    inline bool HoldCounts(Party party, bool isBot, bool goes, bool waits = false)
    {
        return party != Party::Person || (isBot && goes && !waits);
    }

    // Whether a member inside leaves because the run's driver is not coming. A person's party never does by itself
    inline bool LeavesWithoutDriver(Party party, bool lost) { return party != Party::Person && lost; }

    // How long a wiped party has to be back inside, alive, counted from the wipe: the ghost's walk from the
    // graveyard to the entrance plus the wait for the slowest member. Past it the ghost takes the spirit healer and
    // the run ends. A safety bound, never a pace. DungeonClear.WipeRecoverSeconds sets it (DcWipe::RecoveryMs).
    inline constexpr uint32_t kRecoveryMs = 10u * 60u * 1000u;

    // A refused zone-line report is repeated this often (the walk-out's own resend).
    inline constexpr uint32_t kTriggerResendMs = 3000u;

    // What a wipe does to the run.
    enum class Next : uint8_t
    {
        Recover,  // release, run back, rise, try the place again
        End,      // the second wipe at the same place: the run ends wiped out, the members leave after they rise
    };

    // The run's wipes: the place of the last one and how many happened there.
    struct Count
    {
        uint32_t point = 0;
        uint32_t wipes = 0;
    };

    // A wipe at `point` (bosses down): the first at a place recovers, the second at the same place ends the run; a
    // boss killed since the last wipe makes a new place, which recovers once more.
    inline Next OnWipe(Count& count, uint32_t point)
    {
        if (count.wipes == 0 || count.point != point)
        {
            count.point = point;
            count.wipes = 1;
            return Next::Recover;
        }
        ++count.wipes;
        return Next::End;
    }

    // === A raid's tries (PvE development WPE40, WPE.18) ===
    // A raid that runs for its purpose tries a boss up to kRaidTries times, fewer when its tries do not get further:
    // kRaidFlatTries in a row that did not bring the boss lower than the best one. Then it gives the boss up and goes
    // on to the next one; with none left its run ends `stuck`. The count is the boss's own, so another target between
    // two tries does not renew it. A wipe on the way to a boss is a try at him. First values.
    inline constexpr uint32_t kRaidTries = 4;
    inline constexpr uint32_t kRaidFlatTries = 2;
    // The health a boss nobody fought has left, in percent.
    inline constexpr uint32_t kUntouchedPct = 100;

    struct BossTries
    {
        uint32_t boss = 0;  // the run's target at the wipe; 0: it had none
        uint32_t tries = 0;
        uint32_t flat = 0;  // the tries since the best one
        uint32_t bestLeftPct = kUntouchedPct;
        bool givenUp = false;
    };

    enum class RaidNext : uint8_t
    {
        TryAgain,
        NextBoss,  // given up: the driver passes the boss over
        End,       // the run ends: the raid was on its way out, or there is no boss to pass over
    };

    // A raid's wipe. `leftPct`: the lowest health of a boss in the lost fight. `leaving`: the run is on its way out.
    // `tries` gets the number of this try, 0 when the wipe was none.
    inline RaidNext OnRaidWipe(std::vector<BossTries>& all, uint32_t boss, uint32_t leftPct, bool leaving,
                               uint32_t& tries)
    {
        tries = 0;
        if (leaving)
            return RaidNext::End;
        auto it = std::find_if(all.begin(), all.end(), [boss](BossTries const& t) { return t.boss == boss; });
        if (it == all.end())
        {
            BossTries first;
            first.boss = boss;
            it = all.insert(all.end(), first);
        }
        if (it->givenUp)
            return RaidNext::End;
        tries = ++it->tries;
        if (it->tries == 1 || leftPct < it->bestLeftPct)
        {
            it->bestLeftPct = leftPct;
            it->flat = 0;
        }
        else
            ++it->flat;
        if (it->tries < kRaidTries && it->flat < kRaidFlatTries)
            return RaidNext::TryAgain;
        it->givenUp = true;
        return boss ? RaidNext::NextBoss : RaidNext::End;
    }

    // The raid gave a boss up: its run ends `stuck`, not `done`, when no other is left.
    inline bool AnyGivenUp(std::vector<BossTries> const& all)
    {
        return std::any_of(all.begin(), all.end(), [](BossTries const& t) { return t.givenUp; });
    }

    // === A raid runs back too (PvE development WPE41, WPE.27) ===
    // A raid with a purpose releases, runs back and regroups by the rules of a 5-man party below. Two things differ:
    // it is down before the last one is dead, and at the bound it goes on short of a tenth.

    // Enough of a raid to go on with: nine tenths of it (WPE.18; mod-playerbots' LeastToGo of its whole size)
    inline bool EnoughOfRaid(uint32_t count, uint32_t size) { return size != 0 && count * 10 >= size * 9; }

    // A raid is down: nobody fights any more and at least `fractionPct` of it does not stand in the instance (a ghost
    // on its way counts as down). The survivors wait inside, they raise nobody.
    inline bool RaidDown(uint32_t standing, uint32_t size, uint32_t fractionPct, bool fighting)
    {
        return !fighting && size != 0 && standing <= size && (size - standing) * 100 >= size * fractionPct;
    }

    // The row of a boss given up (index = its entry, value = the tries).
    inline char const* GaveUpWord() { return "gave_up"; }

    // getMSTime() stamps: `budgetMs` passed since `sinceMs` (the difference wraps like getMSTimeDiff). A stamp of 0 is
    // "not started" and never overdue.
    inline bool Overdue(uint32_t sinceMs, uint32_t nowMs, uint32_t budgetMs)
    {
        return sinceMs != 0 && nowMs - sinceMs >= budgetMs;
    }

    // The run owner's hold after a wipe, one step per tick once it stands inside again alive.
    enum class Hold : uint8_t
    {
        Wait,   // members still outside or dead, or the retry wait runs: the run stays paused
        Retry,  // all are back and the wait passed: the run goes on to the place (the `retry` row)
        End,    // the recovery's deadline passed with members missing: the run ends wiped out
    };

    // `allBack`: every member stands alive in the run's instance. `allBackSinceMs`: when that was first seen (0: not
    // yet). `wipeMs`: the wipe's stamp. The wait counts from the moment all are back, so the last riser rests too.
    inline Hold HoldStep(bool allBack, uint32_t allBackSinceMs, uint32_t wipeMs, uint32_t nowMs, uint32_t waitMs,
                         uint32_t recoveryMs = kRecoveryMs)
    {
        if (allBack)
            return allBackSinceMs != 0 && Overdue(allBackSinceMs, nowMs, waitMs) ? Hold::Retry : Hold::Wait;
        return Overdue(wipeMs, nowMs, recoveryMs) ? Hold::End : Hold::Wait;
    }

    // A raid's hold: the same, but at the bound it goes on with those that stand inside when they are enough; a late
    // one is no longer waited for.
    inline Hold RaidHoldStep(bool allBack, uint32_t standing, uint32_t size, uint32_t allBackSinceMs, uint32_t wipeMs,
                             uint32_t nowMs, uint32_t waitMs, uint32_t recoveryMs = kRecoveryMs)
    {
        Hold const step = HoldStep(allBack, allBackSinceMs, wipeMs, nowMs, waitMs, recoveryMs);
        return step == Hold::End && EnoughOfRaid(standing, size) ? Hold::Retry : step;
    }

    // The retry row's word (index = the place, value 0, a raid's: how many stand inside).
    inline char const* RetryWord() { return "retry"; }

    // === A death short of a wipe (dungeons WD19, WD.23) ===
    // A member dies while another lives inside the run's instance. A body a raiser can still reach stays a body; one
    // that releases runs back on its own way (DcWipeRecovery::alone), rises inside and rejoins: no wipe row, no hold,
    // and its release's map change is not the run's end. The owner's ghost keeps the run (the members inside wait: no
    // owner on their map drives a rung); the death of the last living member after an early release is the party's
    // wipe, decided at once by the first body that finds nobody alive inside (*One decider* below).

    // What a dead body in a 5-man run does before it may release.
    enum class Death : uint8_t
    {
        Stock,  // no live run of the body's party in this instance: the stock release (spirit healer)
        Held,   // a member lives inside and a raiser can still come: the body waits (the release hold)
        Alone,  // a member lives inside, no raiser comes: the body releases on its own way back; the run goes on
        Wipe,   // nobody of the party alive inside (a released ghost counts dead): the party's wipe (OnWipe)
    };

    // `runLive`: the party's run is live in this instance (its owner here and enabled, or on its way back:
    // DcRecordRules::LookForDriver). `memberAliveInside`: another member stands alive in this instance.
    // `heldForRaiser`: the release hold still waits for a raiser. `waits`: the body was told to "wait here". It is no
    // part of the party (groups-4 GD.5): its death decides no wipe, and alive it is no memberAliveInside.
    inline Death OnBody(bool runLive, bool memberAliveInside, bool heldForRaiser, bool waits = false)
    {
        if (!runLive)
            return Death::Stock;
        if (!memberAliveInside && !waits)
            return Death::Wipe;
        return heldForRaiser ? Death::Held : Death::Alone;
    }

    // What a member risen inside after its way back does.
    enum class Rise : uint8_t
    {
        Rejoin,  // its own way back is over: it goes on with the run (the `back` row; the owner's cursors reset)
        Hold,    // risen after a wipe: the owner's hold (HoldStep) decides the retry
        Leave,   // the run ended (a second wipe, the owner gave up, no run): WD3a's way out
    };

    // `alone`: its way back was its own (a death short of a wipe), not a wipe's; the owner's is not when the party was
    // wiped meanwhile (WipedMeanwhile). `runLive`: the run is not over and its owner not lost. `leaveAfter`: the run
    // ended at the wipe.
    inline Rise OnRisen(bool alone, bool runLive, bool leaveAfter)
    {
        if (leaveAfter || !runLive)
            return Rise::Leave;
        return alone ? Rise::Rejoin : Rise::Hold;
    }

    // A ghost past kRecoveryMs (or with no entrance on its map) gives up its way back. The owner's ends the run.
    enum class GiveUp : uint8_t
    {
        Healer,       // a member: the spirit healer; the run goes on without it (after a wipe the hold ends at
                      // its bound)
        EndWipedOut,  // the owner after a wipe, or its own way back with nobody inside: wiped out (WD3b, WF.13)
        EndFailed,    // the owner's own way back with members inside: the run fails and they leave (WD.23's walk out)
        Hold,         // the owner beside a person: the spirit healer; the run holds (DcWipeHold) until it is back
    };

    // `memberAlive`: another member online stands alive on the run's map; bodies are no party left (DN.7).
    // `awaitsOwner` (DcWipeHold): a counted wipe whose owner never stood inside since. Without it, and with no way of
    // its own, the owner stood again and died once more on the wipe's way.
    inline GiveUp OnGiveUp(bool owner, bool alone, bool memberAlive, bool awaitsOwner)
    {
        if (!owner)
            return GiveUp::Healer;
        return memberAlive && (alone || !awaitsOwner) ? GiveUp::EndFailed : GiveUp::EndWipedOut;
    }

    inline GiveUp OnGiveUp(Party party, bool owner, bool alone, bool memberAlive, bool awaitsOwner)
    {
        return party == Party::Person && owner ? GiveUp::Hold : OnGiveUp(owner, alone, memberAlive, awaitsOwner);
    }

    // The driver that gives up its way back may pass the run on to a tank that stands inside (consolidation-5 CN27c4;
    // a party of bots only). A wiped party of five that rests would have to wait for the driver too, up to the bound of
    // its regroup, and end wiped out: it ends at once, as before. A raid goes on with enough inside.
    inline bool MayPassOn(Party party, bool driver, bool raid, bool rests, bool memberInside)
    {
        return party == Party::Bots && driver && memberInside && (raid || !rests);
    }

    // The row of the tank that took the run over (index = the boss it goes to next, value = the wipes counted so far)
    inline char const* TakeoverWord() { return "takeover"; }

    // The row a member writes when it rises inside after its own way back (index = the place, value 0).
    inline char const* BackWord() { return "back"; }

    // === Who is away from the instance (dungeons-4 WJ1a, WJ.2) ===
    // One record per instance (Util/DcRecord.h). A member's row begins with its way back and is settled where that
    // ends; each member writes its own on whatever thread it is, or a body for the bodies beside it. A body a raiser
    // can still reach has no row: it is not away.
    enum class Away : uint8_t
    {
        OnItsWay,
        GaveUp,  // it is not coming: the spirit healer, another instance, out of the group
        WalksIn,  // the owner beside a person after the spirit healer (GiveUp::Hold): nobody waits, but it comes
        Back,
    };

    struct AwayRow
    {
        uint32_t member = 0;   // GUID counter
        uint32_t sinceMs = 0;  // getMSTime() its way back began
        Away state = Away::OnItsWay;
        bool owner = false;  // the run's owner; one row at most
    };

    struct AwayRecord
    {
        uint32_t group = 0;  // the party's group (GUID counter)
        bool over = false;   // the run ended
        uint32_t ownerLeftMs = 0;  // getMSTime() the run ended because its owner left the instance (0: another end)
        std::vector<AwayRow> rows;
    };

    // The member begins a way back, its first or another one
    inline void SetsOut(AwayRecord& record, uint32_t member, bool owner, uint32_t nowMs)
    {
        std::erase_if(record.rows, [member](AwayRow const& row) { return row.member == member; });
        if (owner)
            for (AwayRow& row : record.rows)
                row.owner = false;
        record.rows.push_back(AwayRow{member, nowMs, Away::OnItsWay, owner});
    }

    // Its way back ended; a member that never began one has no row
    inline void Settle(AwayRecord& record, uint32_t member, Away state)
    {
        for (AwayRow& row : record.rows)
            if (row.member == member)
                row.state = state;
    }

    // A member out of the group on its way is not coming; the row stays, the party is short of it
    inline void LeavesGroup(AwayRecord& record, uint32_t member)
    {
        for (AwayRow& row : record.rows)
            if (row.member == member && (row.state == Away::OnItsWay || row.state == Away::WalksIn))
                row.state = Away::GaveUp;
    }

    // A run begins in the instance, or moves to another tank. After an ended one it starts with the members it has:
    // only those still on their way are missed
    inline void RunBegins(AwayRecord& record)
    {
        if (record.over)
            std::erase_if(record.rows, [](AwayRow const& row) { return row.state != Away::OnItsWay; });
        record.over = false;
        record.ownerLeftMs = 0;
        for (AwayRow& row : record.rows)
            row.owner = false;
    }

    // How long the members inside read that their owner left. They ask every second out of a fight; past it a party
    // that comes to the same instance once more is not sent out by an old mark
    inline constexpr uint32_t kOwnerLeftMs = 120000;

    // Whether a member inside leaves because its run's owner left the instance, alive or for the spirit healer, and
    // so ended the run (dungeons-4 WJ1b)
    inline bool OwnerLeft(Party party, AwayRecord const& record, uint32_t nowMs)
    {
        return party == Party::Bots && record.over && record.ownerLeftMs &&
               static_cast<int32_t>(nowMs - record.ownerLeftMs) < static_cast<int32_t>(kOwnerLeftMs);
    }

    // Whether a ghost on its way back turns to the spirit healer: its run is over, or it has no party any more. A
    // person's party has its dungeon without a run too (RunLive)
    inline bool TurnsBack(Party party, bool grouped, bool over) { return party != Party::Person && (!grouped || over); }

    // Whether the row's member can still arrive. One that logged out never settles its row, so the bound does. The
    // difference is signed: the row may be younger than the reader's look at the clock (another thread wrote it)
    inline bool StillOnItsWay(AwayRow const& row, uint32_t nowMs, uint32_t recoveryMs = kRecoveryMs)
    {
        return row.state == Away::OnItsWay &&
               static_cast<int32_t>(nowMs - row.sinceMs) < static_cast<int32_t>(recoveryMs);
    }

    // A member on the run's map, alive or a body
    struct Standing
    {
        uint32_t member = 0;
        bool alive = false;
        bool tank = false;
        bool healer = false;
    };

    // What the party inside does about its missing members (WJ.2)
    enum class Answer : uint8_t
    {
        GoOn,
        Wait,   // no new fight; one that comes is fought, rest and loot go on
        Leave,  // together; the run failed
    };

    // With one member gone the others go on when the tank and the healer are among them
    inline constexpr std::size_t kEnoughInside = 4;

    // The members the record misses
    enum class Missing : uint8_t
    {
        Nobody,
        Coming,  // one is on its way
        Gone,    // nobody is on its way, and one is not coming
    };

    inline Missing MissingOf(AwayRecord const& record, std::vector<Standing> const& inside, uint32_t nowMs,
                             uint32_t recoveryMs)
    {
        bool gone = false;
        for (AwayRow const& row : record.rows)
        {
            auto const here = std::find_if(inside.begin(), inside.end(),
                                           [&row](Standing const& other) { return other.member == row.member; });
            if (row.state == Away::Back || (here != inside.end() && here->alive))
                continue;
            if (StillOnItsWay(row, nowMs, recoveryMs))
                return Missing::Coming;
            gone = gone || here == inside.end();
        }
        return gone ? Missing::Gone : Missing::Nobody;
    }

    // Wait for whoever is on its way. When nobody is: go on, but short of a member that is not coming only with enough
    // inside. A party without a row was never short of anybody, whatever its size. A body inside counts as inside: the
    // party raises it, or it releases and gets its row. Only a party of bots leaves by itself
    inline Answer PartyAnswer(Party party, AwayRecord const& record, std::vector<Standing> const& inside,
                              uint32_t nowMs, uint32_t recoveryMs = kRecoveryMs)
    {
        Missing const missing = MissingOf(record, inside, nowMs, recoveryMs);
        if (missing == Missing::Coming)
            return Answer::Wait;
        if (missing == Missing::Nobody || party != Party::Bots)
            return Answer::GoOn;
        bool const tank = std::any_of(inside.begin(), inside.end(), [](Standing const& x) { return x.tank; });
        bool const healer = std::any_of(inside.begin(), inside.end(), [](Standing const& x) { return x.healer; });
        return tank && healer && inside.size() >= kEnoughInside ? Answer::GoOn : Answer::Leave;
    }

    // A raid's answer (WPE41): the same, enough are nine tenths of it (`size`: its group)
    inline Answer RaidAnswer(AwayRecord const& record, std::vector<Standing> const& inside, uint32_t size,
                             uint32_t nowMs, uint32_t recoveryMs = kRecoveryMs)
    {
        switch (MissingOf(record, inside, nowMs, recoveryMs))
        {
            case Missing::Coming:
                return Answer::Wait;
            case Missing::Gone:
                return EnoughOfRaid(static_cast<uint32_t>(inside.size()), size) ? Answer::GoOn : Answer::Leave;
            default:
                return Answer::GoOn;
        }
    }

    // The leader's rungs that begin a fight or walk on to one (DungeonClearStrategy): what Answer::Wait holds. Asked
    // for every action of every bot, so the shared prefix goes first
    inline bool GoesToFight(std::string_view action)
    {
        constexpr std::string_view kPrefix = "dungeon clear ";
        if (!action.starts_with(kPrefix))
            return false;
        action.remove_prefix(kPrefix.size());
        return action == "pull" || action == "advance" || action == "engage trash" || action == "engage boss" ||
               action == "room clear" || action == "run event" || action == "objective arrive" ||
               action == "clear stalled";
    }
}

namespace DcWipeRules
{
    // Whether a member risen in another copy of the dungeon than its run's walks out of it by itself. Its party is not
    // there, and it may have none any more; a player's party keeps its bots.
    inline bool LeavesOtherCopy(Party party, bool grouped) { return party == Party::Bots || !grouped; }
}

// A member's way back after a wipe, on the member's own state (its own thread: a ghost walks on the continent's
// map while the run's owner is elsewhere). Set by the first body that sees the wipe, for every member on its map, or
// by a body that releases while another member lives (`alone`, dungeons WD19).
struct DcWipeRecovery
{
    bool active = false;
    bool alone = false;        // its own way back (a death short of a wipe): no hold, it rejoins the run once risen
    bool leaveAfter = false;   // the run ended at this wipe: once risen inside, the member leaves (WD3a's way out)
    uint32_t map = 0;          // the run's map: the ghost walks to the zone line that leads there
    uint32_t instanceId = 0;   // the run's instance
    uint32_t sinceMs = 0;      // getMSTime() of the wipe (never 0)
    uint32_t triggerId = 0;    // the entrance zone line the ghost walks to (0: not chosen yet)
    uint32_t triggerSentMs = 0;
};

// The run owner's hold after a recovering wipe (the run stays enabled and paused until the retry).
struct DcWipeHold
{
    bool active = false;
    bool awaitsOwner = false;     // a counted wipe's (not GiveUp::Hold's), its owner not alive inside since
    uint32_t point = 0;           // the place the party wiped at (the `retry` row's index)
    uint32_t sinceMs = 0;         // getMSTime() of the wipe (never 0)
    uint32_t allBackSinceMs = 0;  // getMSTime() when all members first stood alive inside (0: not yet)
    bool endsRun = false;         // the wipe ended the run: the party leaves together after it (DcWalkOutRules)
    bool riser = false;           // the bodies lie for one that raises itself and then the others (OnRiserHold)
    bool raised = false;          // the same: somebody else than the risers has stood alive inside since the wipe
    std::vector<uint32_t> risers;  // the bodies that could raise themselves at the wipe (GUID counters)
};

namespace DcWipeRules
{
    // === After a full wipe the bodies wait for one that raises itself (dungeons-4 WJ20b) ===
    // A bot's body with a self-resurrection and a resurrection of its own: the wipe is counted and the run rests as
    // after any wipe, but nobody gets a way back. All bodies lie until it has risen and raised them; the regroup's
    // hold then sees all back. When nobody is left to raise, or past kBodyHoldMs, those still dead run back with the
    // wipe's stamp, so the recovery's bound stays the wipe's.

    // The longest a body waits for a resurrection (awareness AW29), from its death; after a wipe, from the wipe
    inline constexpr uint32_t kBodyHoldMs = 300u * 1000u;

    // What the map shows of the hold
    struct RiserFacts
    {
        bool aliveInside = false;  // a member stands alive in the instance
        bool raiserAlive = false;  // one of them can raise
        bool riserLies = false;    // a body can still raise itself and then the others
        bool raised = false;       // DcWipeHold::raised
    };

    enum class RiserHold : uint8_t
    {
        Held,     // the bodies go on lying
        RunBack,  // the hold is over: everybody still dead runs back
        Wipe,     // the party stood again and died again: a wipe of its own (OnWipe)
    };

    // A riser that dies before it raised anybody saved nothing, but costs nothing either: no second wipe is counted
    inline RiserHold OnRiserHold(RiserFacts const& facts, uint32_t wipeMs, uint32_t nowMs)
    {
        if (facts.raised && !facts.aliveInside)
            return RiserHold::Wipe;
        if (Overdue(wipeMs, nowMs, kBodyHoldMs))
            return RiserHold::RunBack;
        return facts.raiserAlive || facts.riserLies ? RiserHold::Held : RiserHold::RunBack;
    }

    // A member seen alive inside while the hold goes on
    inline void NoteStanding(DcWipeHold& hold, uint32_t member)
    {
        if (std::find(hold.risers.begin(), hold.risers.end(), member) == hold.risers.end())
            hold.raised = true;
    }

    // The owner back from its own way: whether a hold it died in goes on. The run then rests on, and the wait for all
    // counts anew; the wipe's stamp, its place and its end stay.
    inline bool HoldGoesOn(DcWipeHold& hold)
    {
        hold.allBackSinceMs = 0;
        return hold.active;
    }

    // === One decider (consolidation-5 CN27c3) ===
    // Whenever nobody of a live run's party stands alive inside, the first body that sees it decides the wipe, in
    // whatever order the deaths, releases and rises came and wherever the run's owner is; the rows are written then.
    // Pinned over generated orderings by tests/dc-wipe-rules-selftest.cpp.

    // While the regroup after a counted wipe waits for an owner outside, those back inside that die again belong to
    // the same wipe. Once the owner has stood inside again it is a new one
    // (`ownerHere`: it is on the map, dead or alive)
    inline bool DecidesWipe(DcWipeHold const& hold, bool ownerHere)
    {
        return ownerHere || !hold.active || !hold.awaitsOwner;
    }

    // The body got its way back for this death already. A wipe's stamp may run out while the body still lies there (one
    // that raised itself after the wipe and died again): the same death is no second wipe
    inline bool HasItsWay(DcWipeRecovery const& way, uint32_t nowMs, uint32_t recoveryMs)
    {
        return way.active && (!way.alone || !Overdue(way.sinceMs, nowMs, recoveryMs));
    }

    // The owner stands inside: what comes next is a wipe of its own
    inline void OwnerStands(DcWipeHold& hold) { hold.awaitsOwner = false; }

    // The owner risen after a way back that began at `wayMs`: the party was wiped while it was away
    inline bool WipedMeanwhile(DcWipeHold const& hold, uint32_t wayMs)
    {
        return hold.active && hold.awaitsOwner && static_cast<int32_t>(hold.sinceMs - wayMs) >= 0;
    }

    // The owner risen after its own way back, no wipe decided since it set out, finds nobody else alive inside: the
    // last one alive left or logged out while the others were ghosts, so no body saw the party go down. The wipe is
    // decided then (CN.132). A person's party is counted by its purpose.
    inline bool LeftBehind(Party party, bool othersAlive) { return party != Party::Person && !othersAlive; }
}

#endif
