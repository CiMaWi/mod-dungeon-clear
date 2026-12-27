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

    // Whether a run is there for a body to come back to. A person's party has its dungeon without one too: before the
    // start, and behind a person that goes first
    inline bool RunLive(Party party, bool ownerHere, bool awayLive)
    {
        return party == Party::Person || ownerHere || awayLive;
    }

    // Whether the regroup's hold waits for a member: beside a person only for the bots that go in. The person itself
    // is waited for by its purpose (DungeonCompanyRules::WaitsFor), and one that stays outside never comes
    inline bool HoldCounts(Party party, bool isBot, bool goes) { return party != Party::Person || (isBot && goes); }

    // Whether the party lived on while its owner was on its own way back. A person carries no marker and may come back
    // first, so its party is read by its purpose's count of wipes, at the owner's death and now. vouched: AliveInside
    // of those that can vouch
    inline bool LivedOn(Party party, bool vouched, uint32_t wipesAtDeath, uint32_t wipesNow)
    {
        return party == Party::Person ? wipesAtDeath == wipesNow : vouched;
    }

    // Whether a member inside stops waiting for the run's owner and leaves. A person's party never does by itself
    inline bool AwayWaitEnds(Party party, bool awayLive) { return party != Party::Person && !awayLive; }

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
    // wipe, decided by the owner on its own thread when it rises (it is away while the others die).

    // What a dead body in a 5-man run does before it may release.
    enum class Death : uint8_t
    {
        Stock,  // no live run of the body's party in this instance: the stock release (spirit healer)
        Held,   // a member lives inside and a raiser can still come: the body waits (the release hold)
        Alone,  // a member lives inside, no raiser comes: the body releases on its own way back; the run goes on
        Wipe,   // nobody of the party alive inside (a released ghost counts dead): the party's wipe (OnWipe)
    };

    // `runLive`: the party's run is live in this instance (its owner here and enabled, or away on its own way back:
    // AwayOwnerLive). `memberAliveInside`: another member stands alive in this instance. `heldForRaiser`: the release
    // hold still waits for a raiser.
    inline Death OnBody(bool runLive, bool memberAliveInside, bool heldForRaiser)
    {
        if (!runLive)
            return Death::Stock;
        if (!memberAliveInside)
            return Death::Wipe;
        return heldForRaiser ? Death::Held : Death::Alone;
    }

    // What a member risen inside after its way back does.
    enum class Rise : uint8_t
    {
        Rejoin,  // its own way back is over: it goes on with the run (the `back` row; the owner's cursors reset)
        Hold,    // risen after a wipe: the owner's hold (HoldStep) decides the retry
        Wipe,    // the owner, risen after its own way back, finds nobody alive inside: the party died while it was
                 // away, so the wipe is decided now (OnWipe at the place, `wipe all`, the hold)
        Leave,   // the run ended (a second wipe, the owner gave up, no run): WD3a's way out
    };

    // `owner`: the risen member owns the run. `alone`: its way back was its own (a death short of a wipe), not a
    // wipe's. `runLive`: the run is still live (the owner's own flag; a member reads the owner inside or the away
    // marker). `leaveAfter`: the run ended at the wipe. `memberAliveInside`: another member stands alive inside.
    inline Rise OnRisen(bool owner, bool alone, bool runLive, bool leaveAfter, bool memberAliveInside)
    {
        if (leaveAfter || !runLive)
            return Rise::Leave;
        if (!alone)
            return Rise::Hold;
        if (owner && !memberAliveInside)
            return Rise::Wipe;
        return Rise::Rejoin;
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

    // `memberInside`: another member online is on the run's map, alive or not.
    inline GiveUp OnGiveUp(bool owner, bool alone, bool memberInside)
    {
        if (!owner)
            return GiveUp::Healer;
        return alone && memberInside ? GiveUp::EndFailed : GiveUp::EndWipedOut;
    }

    inline GiveUp OnGiveUp(Party party, bool owner, bool alone, bool memberInside)
    {
        return party == Party::Person && owner ? GiveUp::Hold : OnGiveUp(owner, alone, memberInside);
    }

    // The `wipe all` row an ending own way back still owes; after a wipe the row is already written.
    inline bool GiveUpWritesWipe(GiveUp decision, bool alone) { return alone && decision == GiveUp::EndWipedOut; }

    // The row a member writes when it rises inside after its own way back (index = the place, value 0).
    inline char const* BackWord() { return "back"; }

    // === The party's death while its owner is away (dungeons WD23-ii) ===
    // Whenever no member of a live run stands alive inside, exactly one wipe is decided, in whatever order the
    // deaths, releases and rises come. A body that finds nobody alive inside marks the members on its map; members
    // that were ghosts then learn it when they rise, and the owner, risen alone, decides the wipe when nobody alive
    // inside can vouch that the party lived on (pinned over generated orderings by tests/dc-wipe-rules-selftest.cpp).

    // What a member knows of another member of its party in the same instance (the same map: the same thread).
    struct Inside
    {
        bool alive = false;    // stands alive in the instance (a body, or a released ghost elsewhere: not alive)
        bool marked = false;   // its away marker says the party died while the owner was away (DcAwayOwner::wiped)
        bool wayOpen = false;  // its own way back is not over yet (risen, its rise not handled: DcWipeRecovery)
    };

    // Another member stands alive inside. `vouchingOnly`: only one that can vouch the party lived on: its marker
    // does not say the party died, and it is not a ghost just risen whose rise is not handled yet.
    inline bool AliveInside(std::vector<Inside> const& others, bool vouchingOnly)
    {
        for (Inside const& other : others)
            if (other.alive && (!vouchingOnly || (!other.marked && !other.wayOpen)))
                return true;
        return false;
    }

    // A member risen inside on its own way back while the run's owner is away: the party died meanwhile unless a
    // member alive inside can vouch that it lived on. A marked member alive inside rose after the party's death too
    // and vouches for nothing (WD22: the second riser beside a marked first one stayed unmarked, the owner's rise
    // counted it alive and the wipe was lost); nor does one risen whose rise is not handled yet.
    inline bool PartyDiedMeanwhile(std::vector<Inside> const& others) { return !AliveInside(others, true); }

    // The run's owner is back inside for a member: it stands alive inside and its own way back is over (its rise has
    // read the markers and decided). An owner risen but not yet ticked is still away: a member that ended its wait or
    // rejoined without its mark before the owner's rise would lose the wipe. Read by a member's end of its wait (the
    // marker cleared) and by a member's rise (rejoin the owner, or wait and learn whether the party died).
    // `ownerWayOpen`: the owner's DcWipeRecovery is still active.
    inline bool OwnerBackInside(bool ownerAliveInside, bool ownerWayOpen) { return ownerAliveInside && !ownerWayOpen; }

    // === Who is away from the instance (dungeons-4 WJ1a, WJ.2) ===
    // One record per instance (Util/DcAwayTable.h). A member's row begins with its way back and is settled where that
    // ends; each member writes its own on whatever thread it is, or a body for the bodies beside it. A body a raiser
    // can still reach has no row: it is not away.
    enum class Away : uint8_t
    {
        OnItsWay,
        GaveUp,  // it is not coming: the spirit healer, another instance, out of the group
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
            if (row.member == member && row.state == Away::OnItsWay)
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

    // The run's owner is not coming: nobody waits for it any more. Beside a person it walks in again (GiveUp::Hold)
    inline bool OwnerGone(Party party, AwayRecord const& record)
    {
        if (party == Party::Person)
            return false;
        for (AwayRow const& row : record.rows)
            if (row.owner && row.state == Away::GaveUp)
                return true;
        return record.over;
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

// A boss the members kill meanwhile has no owner on the map to write its `boss` and `section` rows (review of
// WD17/19/20): the map's thread keeps the credit on the members' markers, and the owner writes the missed rows when it
// is back inside (its Rise::Rejoin or Rise::Wipe), from the members on its map: no write across maps.
struct DcAwayCredit
{
    uint32_t completedMask = 0;  // the instance's completed-encounter mask right after the credit (the row's index)
    uint32_t bits = 0;           // the encounter bits the credit set
};

// The run's owner away on its way back, on each member's own run state. Two write it: the owner's body before it
// releases, for every member on its map (the same thread), and a member that rises inside without the owner, for itself
// (WaitForOwner). Over when the owner stands inside again, when the instance's record says that it is not coming
// (OwnerGone), or, the bound below both, past the recovery's time. It tells a member's body and a risen member that the
// run is live though no owner stands on their map.
struct DcAwayOwner
{
    DcAwayOwner() = default;
    DcAwayOwner(uint32_t instance, uint32_t since, bool partyWiped)
        : instanceId(instance), sinceMs(since), wiped(partyWiped)
    {
    }

    uint32_t instanceId = 0;  // the run's instance
    uint32_t sinceMs = 0;     // getMSTime() the wait counts from (0: no owner away): the owner's release, or for a
                              // riser the latest stamp it can tell, which may be its own death's
    bool wiped = false;       // the party died inside while the owner was away (set on the member by the last body,
                              // or by a member risen alone that finds nobody alive inside): the owner's Rise::Wipe
    std::vector<DcAwayCredit> credits;  // the bosses credited while the owner was away, in the order they fell
};

namespace DcWipeRules
{
    // The away marker holds for this instance and has not passed the recovery's bound.
    inline bool AwayOwnerLive(DcAwayOwner const& away, uint32_t instanceId, uint32_t nowMs,
                              uint32_t recoveryMs = kRecoveryMs)
    {
        return away.sinceMs != 0 && away.instanceId == instanceId && !Overdue(away.sinceMs, nowMs, recoveryMs);
    }

    // The owner may still come: the marker holds and no row says that the owner is not coming (`ownerGone`: OwnerGone).
    inline bool OwnerMayCome(DcAwayOwner const& away, bool ownerGone, uint32_t instanceId, uint32_t nowMs,
                             uint32_t recoveryMs = kRecoveryMs)
    {
        return !ownerGone && AwayOwnerLive(away, instanceId, nowMs, recoveryMs);
    }

    // The stamp a marker that ended goes on with (0: the wait is over, the member leaves). An owner on the map with its
    // run on, alive or a body, has not given up; one that is gone for certain ends every wait; else a living member
    // there that waits for a later death of the owner knows better. Stamps are taken over, never made, so the wait for
    // an owner elsewhere stays bounded.
    inline uint32_t AwayGoesOn(bool ownerOnMap, bool ownerGone, std::vector<DcAwayOwner const*> const& living,
                               uint32_t instanceId, uint32_t nowMs, uint32_t recoveryMs = kRecoveryMs)
    {
        if (ownerOnMap)
            return nowMs;
        if (ownerGone)
            return 0;
        DcAwayOwner const* latest = nullptr;
        for (DcAwayOwner const* const other : living)
            if (AwayOwnerLive(*other, instanceId, nowMs, recoveryMs) &&
                (!latest || nowMs - other->sinceMs < nowMs - latest->sinceMs))
                latest = other;
        return latest ? latest->sinceMs : 0;
    }

    // A member risen inside without the run's owner waits for it (dungeons WJ1c), from the latest stamp it can tell:
    // its own way back's start, what its map knows (`known`: AwayGoesOn, 0: nothing) or the marker it has. An older one
    // would run out over an owner that died after the member and is still on its way. `diedMeanwhile`:
    // PartyDiedMeanwhile of the others as it rises. It decides alone: a mark from an owner's earlier absence says
    // nothing about this one.
    inline void WaitForOwner(DcAwayOwner& away, uint32_t instanceId, uint32_t known, uint32_t wayMs, uint32_t nowMs,
                             bool diedMeanwhile)
    {
        uint32_t const since = known && nowMs - known < nowMs - wayMs ? known : wayMs;
        if (!away.sinceMs || away.instanceId != instanceId)
            away = DcAwayOwner{instanceId, since, false};
        else if (nowMs - since < nowMs - away.sinceMs)
            away.sinceMs = since;
        away.wiped = diedMeanwhile;
    }

    // Whether a member risen in another copy of the dungeon than its run's walks out of it by itself. Its party is not
    // there, and it may have none any more; a player's party keeps its bots.
    inline bool LeavesOtherCopy(Party party, bool grouped) { return party == Party::Bots || !grouped; }

    inline uint32_t BitCount(uint32_t mask)
    {
        uint32_t n = 0;
        for (; mask; mask &= mask - 1)
            ++n;
        return n;
    }

    // A boss credit while no run's owner stands on the map, kept on a member's live marker (the caller checks
    // AwayOwnerLive): each encounter bit once. False: nothing to keep (another instance, no bits, kept already).
    inline bool NoteAwayCredit(DcAwayOwner& away, uint32_t instanceId, uint32_t completedMask, uint32_t bits)
    {
        if (away.instanceId != instanceId)
            return false;
        for (DcAwayCredit const& kept : away.credits)
            bits &= ~kept.bits;
        if (!bits)
            return false;
        away.credits.push_back(DcAwayCredit{completedMask | bits, bits});
        return true;
    }

    // A member's own end of its wait (it sees the owner alive inside before the owner's rise read the markers): the
    // wait is over, the credits it kept stay for the owner to write.
    inline void EndAwayWait(DcAwayOwner& away)
    {
        if (away.credits.empty())
        {
            away = DcAwayOwner{};
            return;
        }
        away.sinceMs = 0;
        away.wiped = false;
    }

    // The owner back inside: the credits the members on its map kept, each encounter bit once, in the order the
    // bosses fell (a later credit's mask holds more bits). Markers of another instance do not count.
    inline std::vector<DcAwayCredit> MissedCredits(std::vector<DcAwayOwner const*> const& markers,
                                                   uint32_t instanceId)
    {
        std::vector<DcAwayCredit> all;
        for (DcAwayOwner const* marker : markers)
            if (marker && marker->instanceId == instanceId)
                all.insert(all.end(), marker->credits.begin(), marker->credits.end());
        std::stable_sort(all.begin(), all.end(), [](DcAwayCredit const& a, DcAwayCredit const& b)
                         { return BitCount(a.completedMask) < BitCount(b.completedMask); });
        std::vector<DcAwayCredit> missed;
        uint32_t seen = 0;
        for (DcAwayCredit const& credit : all)
        {
            uint32_t const bits = credit.bits & ~seen;
            if (!bits)
                continue;
            seen |= bits;
            missed.push_back(DcAwayCredit{credit.completedMask, bits});
        }
        return missed;
    }
}

// A member's way back after a wipe, on the member's own run state (its own thread: a ghost walks on the continent's
// map while the run's owner is elsewhere). Set by the first body that sees the wipe, for every member on its map, or
// by a body that releases while another member lives (`alone`, dungeons WD19).
struct DcWipeRecovery
{
    bool active = false;
    bool alone = false;        // its own way back (a death short of a wipe): no hold, it rejoins the run once risen
    bool leaveAfter = false;   // the run ended at this wipe: once risen inside, the member leaves (WD3a's way out)
    uint32_t map = 0;          // the run's map: the ghost walks to the zone line that leads there
    uint32_t instanceId = 0;   // the run's instance
    uint32_t point = 0;        // the owner's own way back: the run's place at its death, for a late `wipe all` row
    uint32_t wipes = 0;        // the same beside a person: its purpose's count of wipes at that death (LivedOn)
    uint32_t sinceMs = 0;      // getMSTime() of the wipe (never 0)
    uint32_t triggerId = 0;    // the entrance zone line the ghost walks to (0: not chosen yet)
    uint32_t triggerSentMs = 0;
};

// The run owner's hold after a recovering wipe (the run stays enabled and paused until the retry).
struct DcWipeHold
{
    bool active = false;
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
}

#endif
