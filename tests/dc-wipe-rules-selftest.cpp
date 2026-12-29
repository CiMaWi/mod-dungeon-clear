/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the rules for a wipe in a 5-man run (src/Ai/Dungeon/DungeonClear/Util/DcWipeRules.h,
// dungeons WD3b): the first wipe at a place recovers, the second at the same place ends the run, a boss down makes a
// new place, the retry wait, the recovery's deadline and the retry row's word. Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcRecordRules.h"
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

// === The party's deaths and the owner's absence (dungeons WD23-ii, WJ1c) ===
// A model of the wiring (Action/DcWipeActions.cpp: NoteBody, Risen, GiveUp, the away wait and the hold in Execute) for
// five bots that die, release, rise, give up and come back in a generated interleaving, each several times, on a clock.
// After every step each member's AI ticks in a random order (a risen owner whose own tick comes after the others').
// The invariants:
// - One wipe decision each time a live run's party has nobody alive inside, else none. An owner away on its own way
//   decides once as it rises, however often the party died meanwhile; one away after a wipe decides nothing (its rise
//   goes into the hold, which tries again); one that gives up with a member's body inside leaves it open (no_way_back).
// - A member alive inside a live run has its owner on the map, a live away marker or a way out.
// - No live run loses a member by a marker's bound while its owner is on the map.
// - A regroup after a wipe ends in another try only with every member alive inside.
// - Once the run is over, everybody alive inside gets a way out; so does a member risen in another copy at once.
// - No body of a live run takes the stock way, but one past its own bound with nobody inside that knows of a later
//   death of the owner: it could not learn it, as a living member there could not.
// And of the record of the members away (dungeons-4 WJ1a), written as the wiring writes it, members logging out too:
// - Never "go on" with a member on its way, never "wait" for one longer than the bound or for nobody; five alive inside
//   always go on; "leave" only when one is not coming and the tank, the healer or two others are missing.
// And of the bodies that lie for one that raises itself (dungeons-4 WJ20b), the healer and another raiser among them:
// - They lie only while a raiser stands or a riser lies, never past the bound, and a full wipe is decided as any other,
//   but one that only risers stood up from is none of its own.
// - When every bound has passed nobody lies in a live run: all stand, or whoever is dead ran back, or the run is over.
// - A tick after the owner gave up or the run is over nobody waits for it, and no ghost of the run is on its way or in.
enum class Pos : uint8_t
{
    Alive,
    Body,
    Ghost,
    Copy,     // alive in another copy of the dungeon
    Outside,  // risen by the spirit healer, or gone by its way out
};

enum class Ev : uint8_t
{
    Die,
    Release,
    Rise,
    GiveUp,
    RiseElsewhere,  // in another copy of the dungeon
    LogOut,         // a ghost on its way: nothing settles its row
    SelfRise,       // a body with a self-resurrection stands up
    Raise,          // a living raiser raises the body
    None,
};

struct Member
{
    Pos pos = Pos::Alive;
    DcWipeRecovery way;
    DcAwayOwner away;
    bool exit = false;
    bool held = false;  // a raiser may still come while it lies (the release hold)
    uint32_t diedMs = 0;
    int deaths = 0;
    bool selfRes = false;   // a body that can raise itself
    uint32_t setOutMs = 0;  // the test's own account: on its way since (0: not away)
    bool gone = false;      // the same: not coming

    bool OnMap() const { return pos == Pos::Alive || pos == Pos::Body; }
};

// === The run on its driver's bot, and in the instance's record (consolidation-5 CN27c2) ===
// The stand-in for DcRunState: what the two wirings move, keep and read
struct TestRun
{
    bool enabled = false;
    bool paused = false;
    DcWipeHold wipeHold;
    uint32_t startMs = 0;
    uint32_t runMap = 0;
    uint32_t runInstance = 0;
    DcRunRowRules::Fight fight;
    uint32_t telemetry = 0;  // outlives a run's end, as the test extras and the wing do

    TestRun Kept() const
    {
        TestRun kept;
        kept.telemetry = telemetry;
        return kept;
    }
    void Reset() { *this = Kept(); }
    void BeginWipeHold(uint32_t point, uint32_t sinceMs, bool endsRun)
    {
        paused = true;
        wipeHold = DcWipeHold{};
        wipeHold.active = true;
        wipeHold.point = point;
        wipeHold.sinceMs = sinceMs;
        wipeHold.endsRun = endsRun;
    }
};

// Where the run lives and what a bot reads of it. Old: each bot has its own state, the driver's is the run, wherever
// the driver is. New: Util/DcRecord.cpp over DcRecordRules, the run in the instance and the driver a name.
struct Wiring
{
    enum class Kind : uint8_t
    {
        Bot,
        Record,
        NoFacts,  // the record without what a driver outside knows of its run
        NoAnew,   // the record without the world thread's note of a fight that began or ended meanwhile
    };

    explicit Wiring(Kind which = Kind::Bot) : kind(which) {}
    // The away half holds atomics, a party is copied
    Wiring(Wiring const& other) { *this = other; }
    Wiring& operator=(Wiring const& other)
    {
        kind = other.kind;
        own = other.own;
        inside = other.inside;
        run = other.run;
        away.driver = other.away.driver.load();
        away.mail = other.away.mail.load();
        away.facts = other.away.facts;
        away.holdPoint = other.away.holdPoint;
        away.holdSinceMs = other.away.holdSinceMs;
        return *this;
    }

    Kind kind = Kind::Bot;
    std::array<TestRun, 5> own;
    std::array<bool, 5> inside{true, true, true, true, true};
    TestRun run;
    DcRecordRules::AwayHalf away;

    static uint32_t Name(std::size_t i) { return static_cast<uint32_t>(i) + 100u; }
    bool Records() const { return kind != Kind::Bot; }
    bool Drives(std::size_t i) const { return Records() && away.driver == Name(i); }

    void Begin(std::size_t i, uint32_t now)
    {
        if (Records())
            DcRecordRules::Drives(run, away, Name(i), own[i]);
        TestRun& mine = Of(i);
        mine.enabled = true;
        mine.startMs = now;
        mine.runMap = 33u;
        mine.runInstance = 7u;
        mine.telemetry = 1u;
    }
    // DcRun::Of
    TestRun& Of(std::size_t i)
    {
        if (!Drives(i) || !inside[i])
            return own[i];
        DcRecordRules::Deliver(run, away);
        return run;
    }
    // DcRecord::FactsOf
    DcRecordRules::Facts FactsOf(std::size_t i)
    {
        if (!Records() || (Drives(i) && inside[i]))
            return DcRecordRules::FactsOf(Of(i));
        return Drives(i) ? away.facts : DcRecordRules::Facts{};
    }
    // DcRecord::Driven, and what the test itself knows
    TestRun& Driven(std::size_t i)
    {
        if (!Drives(i))
            return own[i];
        DcRecordRules::Deliver(run, away);
        return run;
    }
    DcRecordRules::Facts EndRun(std::size_t i)
    {
        if (Drives(i) && inside[i])
            return DcRecordRules::EndInside(run, away, own[i]);
        DcRecordRules::Facts const facts = Records() ? DcRecordRules::Facts{} : DcRecordRules::FactsOf(own[i]);
        own[i].Reset();
        return Drives(i) ? DcRecordRules::EndOutside(away) : facts;
    }
    void Hold(std::size_t i, uint32_t point, uint32_t sinceMs)
    {
        if (!Records() || inside[i])
            Of(i).BeginWipeHold(point, sinceMs, false);
        else if (Drives(i))
            DcRecordRules::HoldFromOutside(away, point, sinceMs);
    }
    // The bot stands in the instance, or does not any more
    void Moves(std::size_t i, bool isInside)
    {
        if (inside[i] && !isInside && Drives(i))
        {
            DcRecordRules::Deliver(run, away);
            DcRecordRules::DriverLeaves(run, away, own[i]);
            if (kind == Kind::NoFacts)
                away.facts = DcRecordRules::Facts{};
        }
        inside[i] = isInside;
    }
    // Its state goes with its AI
    void LogsOut(std::size_t i)
    {
        own[i] = TestRun{};
        if (Drives(i))
            DcRecordRules::EndOutside(away);
    }
    // DcRunStop::NoteFights, on the world thread
    void NoteFight(std::size_t i, uint32_t now, bool inCombat)
    {
        TestRun& mine = Driven(i);
        if (!mine.enabled)
            return;
        DcRunRowRules::FightRow row;
        DcRunRowRules::ObserveFight(mine.fight, now, inCombat, inCombat ? 5u : 0u, false, row);
        if (kind != Kind::NoAnew && Drives(i) && !inside[i] && kind != Kind::NoFacts)
            away.facts = DcRecordRules::FactsOf(mine);
    }
};

struct Party
{
    static constexpr uint32_t INSTANCE = 7u;
    static constexpr uint32_t WAIT_MS = 30000u;
    static constexpr uint32_t RELEASE_MS = 300000u;  // a held body releases by then
    static constexpr uint32_t SLICE_MS = 30000u;     // the longest time between two ticks

    std::array<Member, 5> m;
    std::size_t owner = 0;
    // Leaves out one of WJ1c's four rules, one of WJ1a's (5, 6), a hold's end with its owner (7) or a riser's own look
    // (8), as the wiring was before
    int without = 0;
    uint32_t now = 1000u;
    Wiring wiring;
    DcRecordRules::Facts ended;  // the run's facts as its end row reads them
    DcWipeRules::Count count;
    uint32_t point = 0;
    int wipes = 0;
    int expected = 0;
    bool owes = false;    // the party died while the owner was on its own way back
    bool counted = true;  // the wipes can be told: no member left a live run
    bool diedAll = false;
    bool gaveUp = false;   // the owner
    bool retried = false;  // a hold ended in another try
    int decidedWrong = 0;
    int stock = 0;
    int untold = 0;    // a body past its bound, a later death of the owner known to nobody inside
    int blind = 0;     // alive inside a live run, knowing nothing of its owner
    int lost = 0;      // left by the bound beside the owner
    int early = 0;     // the run went on out of a hold with a member missing
    int stranded = 0;  // alive in an instance without a way out, the run over or elsewhere
    static constexpr std::size_t TANK = 1;
    static constexpr std::size_t HEALER = 3;
    DcWipeRules::AwayRecord record;
    int goneTicks = 0;  // steps since the owner is known not to come
    int answered = 0;   // the record's answer was wrong
    int waitsOn = 0;    // waits for an owner that is not coming
    int walksIn = 0;    // a ghost of an ended run on its way, or risen inside
    std::array<int, 3> answers{};
    bool stood = false;       // the test's own account: more than risers stood in the hold
    int holds = 0;            // wipes whose bodies lay for a riser
    int savedInside = 0;      // of them, those nobody ran back from
    int ranBack = 0;          // of them, those somebody did
    int unheld = 0;           // a body lies in a hold that nobody can end
    bool noBound = false;     // leaves out the hold's bound

    explicit Party(std::size_t who = 0, Wiring::Kind kind = Wiring::Kind::Bot) : owner(who), wiring(kind)
    {
        wiring.Begin(owner, now);
    }

    // The truth, for the test's own account and for what the owner's bot does inside
    TestRun& Run() { return wiring.Driven(owner); }
    TestRun const& Run() const { return const_cast<Party*>(this)->Run(); }
    bool Going() const { return Run().enabled; }
    // What a bot inside reads as its own run (DcRun::Of)
    bool Drives(std::size_t i) const { return const_cast<Party*>(this)->wiring.Of(i).enabled; }
    void MoveTo(std::size_t i, Pos pos)
    {
        m[i].pos = pos;
        wiring.Moves(i, m[i].OnMap());
    }

    int Wrong() const
    {
        return decidedWrong + stock + blind + lost + early + stranded + answered + waitsOn + walksIn + unheld;
    }

    static bool CanRaise(std::size_t i) { return i == HEALER || i == HEALER + 1; }
    bool IsRiser(std::size_t i) const { return m[i].pos == Pos::Body && m[i].selfRes && CanRaise(i); }
    bool Lies(std::size_t i) const { return Run().wipeHold.riser && OwnerHere() && m[i].pos == Pos::Body && !m[i].way.active; }

    // LookAtHold
    DcWipeRules::RiserFacts LookAtHold(std::size_t without = 5)
    {
        DcWipeRules::RiserFacts facts;
        for (std::size_t i = 0; i < m.size(); ++i)
            if (m[i].pos == Pos::Alive)
            {
                facts.aliveInside = true;
                facts.raiserAlive = facts.raiserAlive || CanRaise(i);
                DcWipeRules::NoteStanding(Run().wipeHold, Id(i));
            }
            else if (i != without)
                facts.riserLies = facts.riserLies || IsRiser(i);
        facts.raised = Run().wipeHold.raised;
        return facts;
    }

    DcWipeRules::RiserHold HoldAnswer(std::size_t without = 5)
    {
        DcWipeRules::RiserFacts const facts = LookAtHold(without);
        return DcWipeRules::OnRiserHold(facts, noBound ? now : Run().wipeHold.sinceMs, now);
    }

    void EndRiserHold()
    {
        Run().wipeHold.riser = false;
        ++ranBack;
        if (m[owner].pos == Pos::Body && without != 7)
            for (Member& x : m)
                if (x.pos == Pos::Alive)
                    x.away = DcAwayOwner{INSTANCE, Run().wipeHold.sinceMs, false};
        MarkWays(false, false, Run().wipeHold.sinceMs);
    }

    void BeginRiserHold()
    {
        Run().wipeHold.riser = true;
        stood = false;
        ++holds;
        for (std::size_t i = 0; i < m.size(); ++i)
        {
            if (IsRiser(i))
                Run().wipeHold.risers.push_back(Id(i));
            if (!m[i].OnMap())
                continue;
            m[i].away = DcAwayOwner{};
            if (m[i].way.active)
                Settle(i, DcWipeRules::Away::Back);
            m[i].way = DcWipeRecovery{};
        }
    }

    static uint32_t Id(std::size_t i) { return static_cast<uint32_t>(i) + 100u; }
    bool OwnerGone() const { return without != 5 && DcWipeRules::OwnerGone(DcWipeRules::Party::Bots, record); }
    void SetOut(std::size_t i, bool isOwner) { SetOut(i, isOwner, now); }
    void SetOut(std::size_t i, bool isOwner, uint32_t sinceMs)
    {
        DcWipeRules::SetsOut(record, Id(i), isOwner, sinceMs);
        m[i].setOutMs = sinceMs;
        m[i].gone = false;
    }
    void Settle(std::size_t i, DcWipeRules::Away state)
    {
        DcWipeRules::Settle(record, Id(i), state);
        m[i].setOutMs = 0;
        m[i].gone = state == DcWipeRules::Away::GaveUp;
    }
    void EndRun()
    {
        ended = wiring.EndRun(owner);
        record.over = true;
    }
    bool TurnsBack() const
    {
        return without != 6 && DcWipeRules::TurnsBack(DcWipeRules::Party::Bots, true, record.over);
    }
    DcWipeRules::Answer Answer() const
    {
        std::vector<DcWipeRules::Standing> inside;
        for (std::size_t i = 0; i < m.size(); ++i)
            if (m[i].OnMap())
                inside.push_back({Id(i), m[i].pos == Pos::Alive, i == TANK, i == HEALER});
        return DcWipeRules::PartyAnswer(DcWipeRules::Party::Bots, record, inside, now);
    }

    bool OwnerHere() const { return m[owner].OnMap() && Drives(owner); }
    // Somebody alive inside knows that the owner is still on its way, or it lies here
    bool AnyoneKnows() const
    {
        bool knows = OwnerHere();
        for (Member const& x : m)
            knows = knows || (x.pos == Pos::Alive && DcWipeRules::AwayOwnerLive(x.away, INSTANCE, now));
        return knows;
    }
    bool OwnerOverdue() const
    {
        return m[owner].pos == Pos::Ghost && DcWipeRules::Overdue(m[owner].way.sinceMs, now, DcWipeRules::kRecoveryMs);
    }
    bool OwnerInside() const
    {
        return OwnerHere() && DcWipeRules::OwnerBackInside(m[owner].pos == Pos::Alive, m[owner].way.active);
    }

    std::vector<DcWipeRules::Inside> Others(std::size_t self) const
    {
        std::vector<DcWipeRules::Inside> others;
        for (std::size_t j = 0; j < m.size(); ++j)
            if (j != self && m[j].OnMap())
                others.push_back(DcWipeRules::Inside{m[j].pos == Pos::Alive, m[j].away.wiped, m[j].way.active});
        return others;
    }

    int AliveInside() const
    {
        int alive = 0;
        for (Member const& x : m)
            alive += x.pos == Pos::Alive ? 1 : 0;
        return alive;
    }

    static DcWipeRecovery Way(bool alone, bool leaveAfter, uint32_t since)
    {
        DcWipeRecovery way;
        way.active = true;
        way.alone = alone;
        way.leaveAfter = leaveAfter;
        way.instanceId = INSTANCE;
        way.sinceMs = since;
        return way;
    }

    void MarkWays(bool leaveAfter, bool wiped) { MarkWays(leaveAfter, wiped, now); }
    void MarkWays(bool leaveAfter, bool wiped, uint32_t sinceMs, std::size_t only = 5)
    {
        for (std::size_t i = 0; i < m.size(); ++i)
            if (m[i].pos == Pos::Body && (only == 5 || only == i))
            {
                m[i].way = Way(false, leaveAfter, sinceMs);
                m[i].away.wiped = m[i].away.wiped || wiped;
                SetOut(i, Drives(i), sinceMs);
            }
    }

    void ClearAway()
    {
        for (Member& x : m)
            if (x.OnMap())
                x.away = DcAwayOwner{};
    }

    void Leave()
    {
        for (Member& x : m)
            x.exit = x.exit || x.pos == Pos::Alive;
    }

    // The wipe's decision; true: the run ended at it
    bool Decide()
    {
        ++wipes;
        DcWalkOutRules::AtWipe const at = DcWalkOutRules::OnWipeDecided(
            DcWipeRules::OnWipe(count, point) == DcWipeRules::Next::End, Run().wipeHold.active && Run().wipeHold.endsRun,
            DcWalkOutRules::Stage::NotStarted, DcWipeRules::Party::Bots);
        Run().wipeHold = DcWipeHold{};
        if (at == DcWalkOutRules::AtWipe::EndNow)
        {
            EndRun();
            return true;
        }
        Run().BeginWipeHold(0u, now, at == DcWalkOutRules::AtWipe::HoldThenLeave);
        return false;
    }

    void NoteBody(std::size_t i, bool held)
    {
        Member& self = m[i];
        if (self.pos != Pos::Body ||
            (self.way.active && !DcWipeRules::Overdue(self.way.sinceMs, now, DcWipeRules::kRecoveryMs)))
            return;
        bool const ownerHere = OwnerHere();
        if (Lies(i))
            switch (HoldAnswer())
            {
                case DcWipeRules::RiserHold::Held:
                    return;
                case DcWipeRules::RiserHold::RunBack:
                    EndRiserHold();
                    return;
                case DcWipeRules::RiserHold::Wipe:
                    break;
            }
        if (self.away.sinceMs && !DcWipeRules::OwnerMayCome(self.away, OwnerGone(), INSTANCE, now))
            if (uint32_t const goesOn = WaitGoesOn(i))
                self.away.sinceMs = goesOn;
        bool const awayLive = DcWipeRules::OwnerMayCome(self.away, OwnerGone(), INSTANCE, now);
        switch (DcWipeRules::OnBody(ownerHere || awayLive, DcWipeRules::AliveInside(Others(i), false), held))
        {
            case DcWipeRules::Death::Stock:
            case DcWipeRules::Death::Held:
                return;
            case DcWipeRules::Death::Alone:
                self.way = Way(true, false, now);
                SetOut(i, i == owner && ownerHere);
                if (i == owner && ownerHere)
                    for (std::size_t j = 0; j < m.size(); ++j)
                        if (j != i && m[j].OnMap())
                            m[j].away = DcAwayOwner{INSTANCE, now, false};
                return;
            case DcWipeRules::Death::Wipe:
                break;
        }
        if (!ownerHere)
        {
            MarkWays(false, awayLive);
            return;
        }
        bool riser = false;
        for (std::size_t j = 0; j < m.size(); ++j)
            riser = riser || IsRiser(j);
        if (riser)
            ClearAway();
        bool const end = Decide();
        if (riser && !end)
            BeginRiserHold();
        else
            MarkWays(end, false);
    }

    void WaitForOwner(std::size_t i, DcWipeRecovery const& way)
    {
        DcWipeRules::WaitForOwner(m[i].away, INSTANCE, WaitGoesOn(i), way.sinceMs, now,
                                  DcWipeRules::PartyDiedMeanwhile(Others(i)));
    }

    uint32_t WaitGoesOn(std::size_t i) const
    {
        std::vector<DcAwayOwner const*> living;
        for (std::size_t j = 0; j < m.size(); ++j)
            if (j != i && m[j].pos == Pos::Alive)
                living.push_back(&m[j].away);
        return without == 3 ? 0u : DcWipeRules::AwayGoesOn(OwnerHere(), OwnerGone(), living, INSTANCE, now);
    }

    // The run goes on out of its hold
    void GoOn()
    {
        if (!Run().wipeHold.active)
            return;
        early += AliveInside() != 5 ? 1 : 0;
        retried = true;
        savedInside += Run().wipeHold.riser ? 1 : 0;
        Run().wipeHold = DcWipeHold{};
    }

    void Risen(std::size_t i, DcWipeRecovery const& way)
    {
        bool const isOwner = Drives(i);
        switch (DcWipeRules::OnRisen(isOwner, way.alone, true, way.leaveAfter,
                                     DcWipeRules::AliveInside(Others(i), isOwner)))
        {
            case DcWipeRules::Rise::Leave:
                m[i].exit = true;
                return;
            case DcWipeRules::Rise::Hold:
                if (isOwner)
                    ClearAway();
                else if (without != 1)
                    WaitForOwner(i, way);
                return;
            case DcWipeRules::Rise::Rejoin:
                if (isOwner)
                {
                    ClearAway();
                    if (without == 2 || !DcWipeRules::HoldGoesOn(Run().wipeHold))
                        GoOn();
                }
                else if (!OwnerInside())
                    WaitForOwner(i, way);
                return;
            case DcWipeRules::Rise::Wipe:
                ClearAway();
                if (Decide())
                    Leave();
                return;
        }
    }

    void GiveUp(std::size_t i)
    {
        Member& self = m[i];
        bool memberInside = false;
        for (std::size_t j = 0; j < m.size(); ++j)
            memberInside = memberInside || (j != i && (m[j].OnMap() || m[j].pos == Pos::Copy));
        bool const isOwner = wiring.FactsOf(i).enabled;
        DcWipeRules::GiveUp const decision = DcWipeRules::OnGiveUp(isOwner, self.way.alone, memberInside);
        if (DcWipeRules::GiveUpWritesWipe(decision, self.way.alone))
            ++wipes;
        if (isOwner)
        {
            expected += owes && !memberInside ? 1 : 0;
            owes = false;
            EndRun();
            gaveUp = true;
        }
        Settle(i, DcWipeRules::Away::GaveUp);
        self.way = DcWipeRecovery{};
        MoveTo(i, Pos::Outside);
    }

    void HoldStep()
    {
        if (Run().wipeHold.riser)
            LookAtHold();
        bool const allBack = AliveInside() == 5;
        if (!allBack)
            Run().wipeHold.allBackSinceMs = 0;
        else if (!Run().wipeHold.allBackSinceMs)
            Run().wipeHold.allBackSinceMs = now;
        DcWipeRules::Hold const step = DcWipeRules::HoldStep(allBack, Run().wipeHold.allBackSinceMs, Run().wipeHold.sinceMs, now, WAIT_MS);
        switch (DcWalkOutRules::OnHoldStep(step == DcWipeRules::Hold::Retry, step == DcWipeRules::Hold::End,
                                           Run().wipeHold.endsRun, DcWalkOutRules::Stage::NotStarted, DcWipeRules::Party::Bots,
                                           0u, true))
        {
            case DcWalkOutRules::AfterHold::Wait:
                return;
            case DcWalkOutRules::AfterHold::Retry:
                GoOn();
                return;
            default:
                EndRun();
                Leave();
        }
    }

    void Tick(std::size_t i)
    {
        Member& self = m[i];
        if (self.exit || self.pos == Pos::Outside)
            return;
        if (self.pos == Pos::Body)
        {
            NoteBody(i, self.held);
            return;
        }
        if (self.pos == Pos::Ghost)
        {
            if (DcWipeRules::Overdue(self.way.sinceMs, now, DcWipeRules::kRecoveryMs) || TurnsBack())
                GiveUp(i);
            return;
        }
        if (self.way.active)
        {
            DcWipeRecovery const way = self.way;
            self.way = DcWipeRecovery{};
            Settle(i, self.pos == Pos::Alive ? DcWipeRules::Away::Back : DcWipeRules::Away::GaveUp);
            if (self.pos == Pos::Alive)
                Risen(i, way);
            else if (without != 4 && DcWipeRules::LeavesOtherCopy(DcWipeRules::Party::Bots, true))
                self.exit = true;
        }
        if (self.pos == Pos::Copy || self.exit)
            return;
        if (Drives(i))
        {
            if (Run().wipeHold.active)
                HoldStep();
            return;
        }
        if (!self.away.sinceMs)
            return;
        if (OwnerInside())
        {
            DcWipeRules::EndAwayWait(self.away);
            return;
        }
        if (!DcWipeRules::AwayWaitEnds(DcWipeRules::Party::Bots,
                                       DcWipeRules::OwnerMayCome(self.away, OwnerGone(), INSTANCE, now)))
            return;
        self.away.sinceMs = WaitGoesOn(i);
        if (self.away.sinceMs)
            return;
        lost += OwnerHere() ? 1 : 0;
        counted = counted && !Going();
        Leave();
    }

    void Apply(std::size_t i, Ev ev)
    {
        Member& self = m[i];
        switch (ev)
        {
            case Ev::Die:
                if (self.pos != Pos::Alive)
                    return;
                self.pos = Pos::Body;
                self.diedMs = now;
                ++self.deaths;
                return;
            case Ev::Release:
            {
                if (self.pos != Pos::Body)
                    return;
                if (Lies(i))
                {
                    // Only one that gives up its self-resurrection releases out of the hold (RiserReleases)
                    if (!self.selfRes)
                        return;
                    if ((i == owner && without != 7) || HoldAnswer(i) != DcWipeRules::RiserHold::Held)
                        EndRiserHold();
                    else
                        MarkWays(false, false, Run().wipeHold.sinceMs, i);
                    MoveTo(i, Pos::Ghost);
                    return;
                }
                bool const ranOut =
                    self.away.sinceMs && !DcWipeRules::AwayOwnerLive(self.away, INSTANCE, now) && !AnyoneKnows();
                NoteBody(i, false);  // the release hold is over
                // An owner past its bound has given up, whoever ticks first
                if (Going() && !self.way.active && !OwnerOverdue())
                    ++(ranOut ? untold : stock);
                MoveTo(i, self.way.active ? Pos::Ghost : Pos::Outside);
                return;
            }
            case Ev::Rise:
            case Ev::RiseElsewhere:
                // At the door the ghost asks first whether its run is over; its tick turns it back
                if (self.pos != Pos::Ghost || TurnsBack())
                    return;
                walksIn += record.over ? 1 : 0;
                MoveTo(i, ev == Ev::Rise ? Pos::Alive : Pos::Copy);
                if (Going() && i == owner)
                {
                    expected += owes && ev == Ev::Rise ? 1 : 0;
                    owes = false;
                    // Its way out takes the owner from its run, and the run ends
                    if (ev != Ev::Rise)
                        ended = wiring.EndRun(i);
                }
                return;
            case Ev::SelfRise:
            case Ev::Raise:
                if (self.pos != Pos::Body)
                    return;
                // It notes the party's death before it stands: no other body may have ticked since
                if (ev == Ev::SelfRise)
                {
                    expected += !AliveInside() && OwnerHere() && !Run().wipeHold.riser ? 1 : 0;
                    if (without != 8)
                        NoteBody(i, true);
                }
                self.pos = Pos::Alive;
                self.selfRes = false;
                return;
            case Ev::GiveUp:
                if (self.pos == Pos::Ghost)
                    GiveUp(i);
                return;
            case Ev::LogOut:
                if (self.pos != Pos::Ghost)
                    return;
                MoveTo(i, Pos::Outside);
                self.way = DcWipeRecovery{};
                wiring.LogsOut(i);
                if (i == owner)
                    owes = false;  // its run goes with it, and nobody writes an end
                return;
            case Ev::None:
                return;
        }
    }

    // One step: time passes, the events happen, every member ticks once in `order`; a long wait has ticks in between
    void Step(uint32_t passMs, std::vector<std::pair<std::size_t, Ev>> const& events,
              std::vector<std::size_t> const& order)
    {
        for (; passMs > SLICE_MS; passMs -= SLICE_MS)
            Slice(SLICE_MS, {}, order);
        Slice(passMs, events, order);
    }

    void Slice(uint32_t passMs, std::vector<std::pair<std::size_t, Ev>> const& events,
               std::vector<std::size_t> const& order)
    {
        now += passMs;
        for (std::size_t i = 0; i < m.size(); ++i)
            if (Member& x = m[i]; x.exit)
            {
                if (x.way.active)
                    Settle(i, DcWipeRules::Away::GaveUp);  // risen, and out before its rise was handled (the strip)
                bool const gone = x.gone;
                x = Member{};
                MoveTo(i, Pos::Outside);
                x.gone = gone;
            }
        for (std::size_t i = 0; i < m.size(); ++i)
            if (m[i].pos == Pos::Body && now - m[i].diedMs >= RELEASE_MS)
                Apply(i, Ev::Release);
        for (std::size_t i = 0; i < m.size(); ++i)
            stood = stood || Stands(i);
        int const before = AliveInside();
        for (auto const& [i, ev] : events)
            Apply(i, ev);
        for (std::size_t i = 0; i < m.size(); ++i)
            stood = stood || Stands(i);
        if (before && !AliveInside())
        {
            diedAll = true;
            if (OwnerHere())
                expected += !Run().wipeHold.riser || stood ? 1 : 0;
            else if (Going() && m[owner].way.alone)
                owes = true;
        }
        // A fight while two or more stand, one that began before the owner left or after
        wiring.NoteFight(owner, now, AliveInside() >= 2 && AliveInside() < 5);
        for (std::size_t i : order)
            Tick(i);
        Look();
    }

    // Alive in the hold and none of its risers
    bool Stands(std::size_t i) const
    {
        return Run().wipeHold.riser && m[i].pos == Pos::Alive &&
               std::find(Run().wipeHold.risers.begin(), Run().wipeHold.risers.end(), Id(i)) == Run().wipeHold.risers.end();
    }

    void Look()
    {
        bool lies = false;
        bool helps = false;
        for (std::size_t i = 0; i < m.size(); ++i)
        {
            lies = lies || Lies(i);
            helps = helps || (CanRaise(i) && m[i].pos == Pos::Alive) || IsRiser(i);
        }
        unheld += lies && (!helps || now - Run().wipeHold.sinceMs >= DcWipeRules::kBodyHoldMs) ? 1 : 0;
        decidedWrong += counted && wipes != expected ? 1 : 0;
        for (std::size_t i = 0; i < m.size(); ++i)
        {
            Member const& x = m[i];
            blind += Going() && i != owner && x.pos == Pos::Alive && !x.exit && !OwnerHere() &&
                             !DcWipeRules::AwayOwnerLive(x.away, INSTANCE, now)
                         ? 1
                         : 0;
            stranded += x.pos == Pos::Copy && !x.exit ? 1 : 0;
        }
        goneTicks = DcWipeRules::OwnerGone(DcWipeRules::Party::Bots, record) ? goneTicks + 1 : 0;
        // The members that ticked before the owner's end had not heard of it yet
        if (goneTicks > 1)
            for (Member const& x : m)
            {
                waitsOn += x.pos == Pos::Alive && x.away.sinceMs && !x.exit ? 1 : 0;
                walksIn += record.over && x.pos == Pos::Ghost ? 1 : 0;
            }
        LookAtAnswer();
    }

    // Against the test's own account of who is on its way and who is not coming
    void LookAtAnswer()
    {
        bool onWay = false;
        bool gone = false;
        std::size_t inside = 0;
        for (Member const& x : m)
        {
            bool const late = x.setOutMs && now - x.setOutMs >= DcWipeRules::kRecoveryMs;
            onWay = onWay || (x.setOutMs && !late && x.pos != Pos::Alive);
            gone = gone || ((x.gone || late) && !x.OnMap());
            inside += x.OnMap() ? 1 : 0;
        }
        bool const enough = inside >= 4 && m[TANK].OnMap() && m[HEALER].OnMap();
        DcWipeRules::Answer const right = onWay             ? DcWipeRules::Answer::Wait
                                          : gone && !enough ? DcWipeRules::Answer::Leave
                                                            : DcWipeRules::Answer::GoOn;
        DcWipeRules::Answer const answer = Answer();
        answered += answer != right || (AliveInside() == 5 && answer != DcWipeRules::Answer::GoOn) ? 1 : 0;
        ++answers[static_cast<std::size_t>(answer)];
    }

    // Past every bound: whoever still stands inside, the run over, stays there for good
    void CountLeft()
    {
        for (Member const& x : m)
        {
            stranded += !Going() && x.pos == Pos::Alive && !x.exit ? 1 : 0;
            unheld += Going() && x.pos == Pos::Body ? 1 : 0;
        }
    }

    // Whether the two wirings have led to the same party, run and record; else the first thing that differs
    char const* Differs(Party const& other) const
    {
        for (std::size_t i = 0; i < m.size(); ++i)
        {
            Member const& a = m[i];
            Member const& b = other.m[i];
            if (a.pos != b.pos || a.exit != b.exit || a.deaths != b.deaths)
                return "where a member is";
            if (a.way.active != b.way.active || a.way.alone != b.way.alone || a.way.sinceMs != b.way.sinceMs ||
                a.way.leaveAfter != b.way.leaveAfter)
                return "a way back";
            if (a.away.sinceMs != b.away.sinceMs || a.away.wiped != b.away.wiped)
                return "a wait for the owner";
        }
        TestRun const& run = Run();
        TestRun const& theirs = other.Run();
        if (run.enabled != theirs.enabled)
            return "whether the run goes on";
        if (run.enabled &&
            (run.paused != theirs.paused || run.startMs != theirs.startMs || run.fight.sinceMs != theirs.fight.sinceMs))
            return "the run";
        if (run.enabled &&
            (run.wipeHold.active != theirs.wipeHold.active || run.wipeHold.sinceMs != theirs.wipeHold.sinceMs ||
             run.wipeHold.endsRun != theirs.wipeHold.endsRun || run.wipeHold.riser != theirs.wipeHold.riser ||
             run.wipeHold.risers != theirs.wipeHold.risers))
            return "the hold after a wipe";
        if (wipes != other.wipes || record.over != other.record.over)
            return "the wipes or the end";
        if (ended.enabled != other.ended.enabled || ended.startMs != other.ended.startMs ||
            ended.runMap != other.ended.runMap || ended.runInstance != other.ended.runInstance ||
            ended.fight.sinceMs != other.ended.fight.sinceMs)
            return "what the end row says";
        // What a bot keeps past a run's end: read once it is over
        if (!run.enabled && wiring.own[owner].telemetry != other.wiring.own[owner].telemetry)
            return "what a run leaves with its driver";
        if (record.rows.size() != other.record.rows.size())
            return "who is away";
        for (std::size_t i = 0; i < record.rows.size(); ++i)
            if (record.rows[i].member != other.record.rows[i].member ||
                record.rows[i].state != other.record.rows[i].state ||
                record.rows[i].owner != other.record.rows[i].owner)
                return "who is away";
        return nullptr;
    }
};

struct Move
{
    std::size_t who = 0;
    Ev ev = Ev::None;
    uint32_t passMs = 1000u;
};

// Plays the events; `ticks` lists the members that tick after each event, in that order (empty: all, in index order).
Party Play(std::size_t owner, std::vector<Move> const& moves, int without = 0,
           std::vector<std::vector<std::size_t>> const& ticks = {})
{
    std::vector<std::size_t> const all{0, 1, 2, 3, 4};
    Party party(owner);
    party.without = without;
    for (std::size_t e = 0; e < moves.size(); ++e)
        party.Step(moves[e].passMs, {{moves[e].who, moves[e].ev}}, e < ticks.size() ? ticks[e] : all);
    return party;
}

// Generated orderings: who acts, what it does and how long it takes are drawn as the party stands, bodies are held
// for a raiser at random, the owner is in every position. A step holds one event, or two deaths or two rises at once
// (one blow, ghosts that come in together). Then nobody dies any more and the clock runs past every bound.
struct Sweep
{
    int orderings = 0;
    int diedAll = 0;
    int together = 0;
    int again = 0;  // a member died more than once
    int ownerGaveUp = 0;
    int retried = 0;
    int elsewhere = 0;
    int decidedWrong = 0;
    int stock = 0;
    int untold = 0;
    int blind = 0;
    int lost = 0;
    int early = 0;
    int stranded = 0;
    int loggedOut = 0;
    int answered = 0;
    int waitsOn = 0;
    int walksIn = 0;
    int holds = 0;
    int savedInside = 0;
    int ranBack = 0;
    int unheld = 0;
    std::array<int, 3> answers{};
    std::string firstWrong;
    int differ = 0;     // orders in which the two wirings of the run part (Wiring)
    int driverOut = 0;  // orders in which the run's driver was outside while its run went on
    int endedOut = 0;   // and in which the run ended there
    std::string firstDifference;
};

// risers: the raisers die with a self-resurrection in most deaths; noBound: without the hold's bound.
// other, unless Bot: a second party with that wiring of the run gets the same moves and ticks, drawn as the first one stands.
Sweep Generated(int count, int without = 0, bool risers = false, bool noBound = false,
                Wiring::Kind other = Wiring::Kind::Bot)
{
    Sweep sweep;
    std::mt19937 rng(20261216u);
    auto const chance = [&rng](uint32_t percent) { return rng() % 100u < percent; };
    for (int n = 0; n < count; ++n)
    {
        Party party(static_cast<std::size_t>(n) % 5u);
        Party second(party.owner, other);
        party.without = second.without = without;
        party.noBound = second.noBound = noBound;
        bool driverOut = false;
        bool endedOut = false;
        char const* differs = nullptr;
        std::string trace = "owner " + std::to_string(party.owner) + ":";
        bool wrong = false;
        bool elsewhere = false;
        auto const step = [&](uint32_t passMs, std::vector<std::pair<std::size_t, Ev>> const& events)
        {
            std::vector<std::size_t> order{0, 1, 2, 3, 4};
            for (std::size_t k = order.size(); k > 1; --k)
                std::swap(order[k - 1], order[rng() % k]);
            party.Step(passMs, events, order);
            if (other != Wiring::Kind::Bot)
            {
                second.Step(passMs, events, order);
                differs = differs ? differs : party.Differs(second);
            }
            bool const outside = !party.m[party.owner].OnMap();
            endedOut = endedOut || (driverOut && outside && party.record.over);
            driverOut = driverOut || (outside && party.Going());
            if (wrong || !sweep.firstWrong.empty())
                return;
            trace += " +" + std::to_string(passMs / 1000u);
            for (auto const& [i, ev] : events)
                trace += std::string(1, "drugxosa-"[static_cast<std::size_t>(ev)]) + std::to_string(i);
            wrong = party.Wrong() != 0;
        };
        int const steps = 10 + static_cast<int>(rng() % 30u);
        uint32_t const dies = 15u + rng() % 60u;
        for (int s = 0; s < steps; ++s)
        {
            std::vector<std::pair<std::size_t, Ev>> events;
            std::size_t const i = rng() % 5u;
            Member& self = party.m[i];
            Member& same = second.m[i];
            if (self.pos == Pos::Alive && self.deaths < 4 && chance(risers && party.Run().wipeHold.riser ? 2u : dies))
            {
                same.held = self.held = chance(30u);
                same.selfRes = self.selfRes = risers && Party::CanRaise(i) && chance(70u);
                events.emplace_back(i, Ev::Die);
            }
            else if (risers && party.Lies(i) && chance(90u))
            {
                bool raiser = false;
                for (std::size_t j = 0; j < party.m.size(); ++j)
                    raiser = raiser || (Party::CanRaise(j) && party.m[j].pos == Pos::Alive);
                if (self.selfRes || raiser)
                    events.emplace_back(i, raiser ? Ev::Raise : Ev::SelfRise);
            }
            else if (self.pos == Pos::Body)
                events.emplace_back(i, Ev::Release);
            else if (self.pos == Pos::Ghost)
                events.emplace_back(i, chance(4u)   ? Ev::GiveUp
                                       : chance(2u) ? Ev::RiseElsewhere
                                       : chance(3u) ? Ev::LogOut
                                                    : Ev::Rise);
            sweep.loggedOut += !events.empty() && events[0].second == Ev::LogOut ? 1 : 0;
            elsewhere = elsewhere || (!events.empty() && events[0].second == Ev::RiseElsewhere);
            std::size_t const other = rng() % 5u;
            if (!events.empty() && other != i && chance(30u) &&
                ((events[0].second == Ev::Die && party.m[other].pos == Pos::Alive) ||
                 (events[0].second == Ev::Rise && party.m[other].pos == Pos::Ghost)))
            {
                events.emplace_back(other, events[0].second);
                ++sweep.together;
            }
            // A boss down: a new place
            if (!party.Run().wipeHold.active && party.OwnerInside() && chance(20u))
                second.point = ++party.point;
            step(1000u * (1u + rng() % (chance(20u) ? 280u : 40u)), events);
        }
        for (int s = 0; s < 50; ++s)
        {
            std::size_t const i = rng() % 5u;
            step(30000u, {{i, party.m[i].pos == Pos::Body ? Ev::Release : chance(50u) ? Ev::Rise : Ev::None}});
        }
        party.CountLeft();
        sweep.differ += differs ? 1 : 0;
        sweep.driverOut += driverOut ? 1 : 0;
        sweep.endedOut += endedOut ? 1 : 0;
        if (differs && sweep.firstDifference.empty())
            sweep.firstDifference = differs + std::string(", order ") + std::to_string(n);
        ++sweep.orderings;
        sweep.answered += party.answered ? 1 : 0;
        sweep.waitsOn += party.waitsOn ? 1 : 0;
        sweep.walksIn += party.walksIn ? 1 : 0;
        sweep.holds += party.holds;
        sweep.savedInside += party.savedInside;
        sweep.ranBack += party.ranBack;
        sweep.unheld += party.unheld ? 1 : 0;
        for (std::size_t a = 0; a < sweep.answers.size(); ++a)
            sweep.answers[a] += party.answers[a];
        sweep.diedAll += party.diedAll ? 1 : 0;
        sweep.ownerGaveUp += party.gaveUp ? 1 : 0;
        sweep.retried += party.retried ? 1 : 0;
        sweep.elsewhere += elsewhere ? 1 : 0;
        bool again = false;
        for (Member const& x : party.m)
            again = again || x.deaths > 1;
        sweep.again += again ? 1 : 0;
        sweep.decidedWrong += party.decidedWrong ? 1 : 0;
        sweep.stock += party.stock ? 1 : 0;
        sweep.untold += party.untold ? 1 : 0;
        sweep.blind += party.blind ? 1 : 0;
        sweep.lost += party.lost ? 1 : 0;
        sweep.early += party.early ? 1 : 0;
        sweep.stranded += party.stranded ? 1 : 0;
        if (party.Wrong() && sweep.firstWrong.empty())
            sweep.firstWrong = trace;
    }
    return sweep;
}

// === A raid runs back (PvE development WPE41) ===
void RaidRunsBack()
{
    using namespace DcWipeRules;
    Check(RaidDown(0, 40, 90, false) && RaidDown(4, 40, 90, false) && !RaidDown(5, 40, 90, false),
          "a raid of 40 is down with four left standing, not with five");
    Check(!RaidDown(1, 40, 90, true), "not while one still fights");
    Check(!RaidDown(1, 40, 100, false) && RaidDown(0, 40, 100, false) && !RaidDown(0, 0, 90, false),
          "the fraction is the setting's");
    Check(EnoughOfRaid(36, 40) && !EnoughOfRaid(35, 40) && EnoughOfRaid(23, 25) && !EnoughOfRaid(22, 25) &&
              EnoughOfRaid(9, 10) && !EnoughOfRaid(8, 10) && !EnoughOfRaid(0, 0),
          "enough are nine tenths");

    // Who is away: a raid waits for whoever is coming, and short of some it goes on with nine tenths
    AwayRecord record;
    std::vector<Standing> inside;
    for (uint32_t member = 1; member <= 40; ++member)
    {
        record.rows.push_back({member, 1000u, member <= 36 ? Away::Back : Away::GaveUp, member == 1});
        if (member <= 36)
            inside.push_back({member, true, member <= 2, member > 2 && member <= 10});
    }
    Check(RaidAnswer(record, inside, 40, 2000u) == Answer::GoOn, "four are not coming: the raid goes on");
    record.rows[39].state = Away::OnItsWay;
    Check(RaidAnswer(record, inside, 40, 2000u) == Answer::Wait, "one is on its way: it waits");
    Check(RaidAnswer(record, inside, 40, 1000u + kRecoveryMs) == Answer::GoOn, "not past the bound");
    inside.pop_back();
    Check(RaidAnswer(record, inside, 40, 1000u + kRecoveryMs) == Answer::Leave, "five short: it leaves");
    Check(RaidAnswer(AwayRecord{}, inside, 40, 2000u) == Answer::GoOn, "nobody was ever away: it goes on");

    // The hold over whole raids: everyone comes back at a time of its own, or never
    constexpr uint32_t wait = 30000;
    std::mt19937 rng(41);
    uint32_t full = 0;
    uint32_t shortOf = 0;
    uint32_t ended = 0;
    uint32_t wrong = 0;
    for (int raid = 0; raid < 5000; ++raid)
    {
        uint32_t const size = std::vector<uint32_t>{10, 20, 25, 40}[rng() % 4];
        uint32_t const missing = rng() % 3 ? rng() % (size / 5) : 0;
        std::vector<uint32_t> backAt(size, 0);
        for (uint32_t i = missing; i < size; ++i)
            backAt[i] = 60000 + rng() % 500000;
        uint32_t const wipe = 1 + rng();  // the clock wraps
        uint32_t allSince = 0;
        Hold step = Hold::Wait;
        uint32_t standing = 0;
        uint32_t t = 0;
        for (; step == Hold::Wait && t <= 700000; t += 1000)
        {
            standing = static_cast<uint32_t>(
                std::count_if(backAt.begin(), backAt.end(), [t](uint32_t at) { return at && at <= t; }));
            uint32_t const now = wipe + t;
            bool const all = standing == size;
            allSince = !all ? 0 : allSince ? allSince : std::max(now, 1u);
            step = RaidHoldStep(all, standing, size, allSince, std::max(wipe, 1u), now, wait);
        }
        t -= 1000;
        if (!missing)
        {
            ++full;
            uint32_t const last = *std::max_element(backAt.begin(), backAt.end());
            wrong += step != Hold::Retry || t < last + wait || t > last + wait + 2000;
        }
        else if (EnoughOfRaid(size - missing, size))
        {
            ++shortOf;
            wrong += step != Hold::Retry || t < kRecoveryMs || t > kRecoveryMs + 1000 || standing != size - missing;
        }
        else
        {
            ++ended;
            wrong += step != Hold::End || t < kRecoveryMs || t > kRecoveryMs + 1000;
        }
    }
    std::cout << "raid holds: " << full << " all back, " << shortOf << " went on short, " << ended << " ended\n";
    Check(full > 1000 && shortOf > 500 && ended > 500, "the generator covers all three ends of a raid's hold");
    Check(wrong == 0, "raid holds: all back or the bound decides, with nine tenths: " + std::to_string(wrong));
    Check(HoldStep(false, 0, 1000u, 1000u + kRecoveryMs, wait) == Hold::End, "a party of five ends short of one");
}

// === The run in the instance's record answers as the run on its driver's bot did (consolidation-5 CN27c2) ===
void RunInRecord()
{
    for (bool const risers : {false, true})
    {
        Sweep const sweep = Generated(20000, 0, risers, false, Wiring::Kind::Record);
        std::cout << "wirings" << (risers ? ", risers" : "") << ": " << sweep.driverOut
                  << " orders with the driver outside its run, " << sweep.endedOut << " ended there, " << sweep.differ
                  << " differ\n";
        Check(sweep.driverOut > 10000 && sweep.endedOut > 2000,
              "the generator covers a driver outside, and runs that end there");
        Check(sweep.differ == 0,
              "old and new wiring agree: " + std::to_string(sweep.differ) + " (first: " + sweep.firstDifference + ")");
    }
    Sweep const blind = Generated(5000, 0, false, false, Wiring::Kind::NoFacts);
    Sweep const stale = Generated(5000, 0, false, false, Wiring::Kind::NoAnew);
    std::cout << "wirings without a rule: " << blind.differ << " (" << blind.firstDifference << "), " << stale.differ
              << " (" << stale.firstDifference << ") differ\n";
    Check(blind.differ && stale.differ, "the comparison finds a driver outside that knows nothing, or old facts");

    // What the generator's parties of bots alone do not reach: beside a person the run of a driver that gave up rests
    for (Wiring::Kind const kind : {Wiring::Kind::Bot, Wiring::Kind::Record})
    {
        std::string const name = kind == Wiring::Kind::Bot ? "old: " : "new: ";
        Wiring wiring(kind);
        wiring.Begin(2, 50u);
        Check(wiring.Of(2).enabled && !wiring.Of(1).enabled, name + "only the driver reads its run");
        wiring.Moves(2, false);
        wiring.Hold(2, 3u, 900u);
        DcRecordRules::Facts const facts = wiring.FactsOf(2);
        Check(facts.enabled && facts.holds && facts.startMs == 50u, name + "outside it knows that its run rests");
        wiring.Moves(2, true);
        TestRun const& back = wiring.Of(2);
        Check(back.enabled && back.paused && back.wipeHold.active && back.wipeHold.point == 3u &&
                  back.wipeHold.sinceMs == 900u,
              name + "back inside it reads the hold it began outside");
        // `dc off` told to a driver outside
        wiring.Moves(2, false);
        Check(wiring.EndRun(2).enabled && !wiring.FactsOf(2).enabled && !wiring.EndRun(2).enabled,
              name + "outside it ends its run, once");
        wiring.Moves(2, true);
        Check(!wiring.Of(2).enabled && !wiring.Of(2).wipeHold.active, name + "back inside no run is left");
        wiring.Begin(2, 70u);
        Check(wiring.Of(2).enabled && wiring.Of(2).startMs == 70u && !wiring.Of(2).fight.sinceMs,
              name + "the next run begins anew");
    }
    // The one difference: a run is the instance's, so another tank that begins one takes the name of a driver outside.
    // Before, both bots had a run switched on.
    Wiring old(Wiring::Kind::Bot);
    Wiring now(Wiring::Kind::Record);
    for (Wiring* const each : {&old, &now})
    {
        each->Begin(2, 50u);
        each->Moves(2, false);
        each->Begin(1, 60u);
        each->Moves(2, true);
    }
    Check(old.Of(1).enabled && old.Of(2).enabled, "old: a second tank's start leaves two runs in one instance");
    Check(now.Of(1).enabled && now.Of(1).startMs == 60u && !now.Of(2).enabled && !now.FactsOf(2).enabled,
          "new: one run, driven by the one that began it last");
}

// === A raid's tries (PvE development WPE40) ===
// The invariant, over whole raids in which every pull is lost or won at random: no boss is tried more often than
// kRaidTries, a boss given up is never tried again, and a raid that only wipes ends.
void RaidTries()
{
    using namespace DcWipeRules;
    {
        std::vector<BossTries> all;
        uint32_t tries = 0;
        Check(OnRaidWipe(all, 7, 80, false, tries) == RaidNext::TryAgain && tries == 1 &&
                  OnRaidWipe(all, 7, 60, false, tries) == RaidNext::TryAgain && tries == 2 &&
                  OnRaidWipe(all, 7, 40, false, tries) == RaidNext::TryAgain && tries == 3 && !AnyGivenUp(all) &&
                  OnRaidWipe(all, 7, 20, false, tries) == RaidNext::NextBoss && tries == 4 && AnyGivenUp(all),
              "tries that get further: four, then the next boss");
        Check(OnRaidWipe(all, 7, 1, false, tries) == RaidNext::End && tries == 0,
              "a wipe at a boss given up is no try and ends the run");
    }
    {
        std::vector<BossTries> all;
        uint32_t tries = 0;
        OnRaidWipe(all, 7, 60, false, tries);
        OnRaidWipe(all, 7, 60, false, tries);
        Check(OnRaidWipe(all, 7, 90, false, tries) == RaidNext::NextBoss && tries == 3,
              "two tries in a row that got no further: given up after three");
    }
    {
        std::vector<BossTries> all;
        uint32_t tries = 0;
        OnRaidWipe(all, 7, 60, false, tries);
        OnRaidWipe(all, 8, 60, false, tries);
        Check(OnRaidWipe(all, 7, 50, false, tries) == RaidNext::TryAgain && tries == 2,
              "another target between two tries does not renew the count");
        Check(OnRaidWipe(all, 8, 50, true, tries) == RaidNext::End && tries == 0, "a wipe on the way out ends the run");
    }
    {
        std::vector<BossTries> all;
        uint32_t tries = 0;
        RaidNext next = RaidNext::TryAgain;
        for (int wipe = 0; wipe < 3; ++wipe)
            next = OnRaidWipe(all, 0, kUntouchedPct, false, tries);
        Check(next == RaidNext::End && tries == 3, "wipes without a target end the run, no boss is passed over");
    }

    std::mt19937 rng(40);
    uint32_t mostTries = 0;
    uint32_t stuck = 0;
    uint32_t cleared = 0;
    uint32_t broken = 0;
    for (int raid = 0; raid < 20000; ++raid)
    {
        std::vector<BossTries> all;
        uint32_t const bosses = 1 + rng() % 12;
        std::vector<uint32_t> open;
        for (uint32_t boss = 1; boss <= bosses; ++boss)
            open.push_back(boss);
        std::vector<uint32_t> tried(bosses + 1, 0);
        uint32_t const winPercent = rng() % 60;
        uint32_t pulls = 0;
        bool ended = false;
        while (!open.empty() && !ended && ++pulls <= 1000)
        {
            // The driver's target may change between two tries
            std::size_t const at = rng() % 4 ? 0 : rng() % open.size();
            uint32_t const boss = open[at];
            if (rng() % 100 < winPercent)
            {
                open.erase(open.begin() + static_cast<std::ptrdiff_t>(at));
                continue;
            }
            ++tried[boss];
            uint32_t tries = 0;
            RaidNext const next = OnRaidWipe(all, boss, rng() % 101, false, tries);
            broken += tries != tried[boss];
            if (next == RaidNext::NextBoss)
                open.erase(open.begin() + static_cast<std::ptrdiff_t>(at));
            ended = next == RaidNext::End;
        }
        broken += ended || pulls > bosses * kRaidTries;
        for (uint32_t const count : tried)
            mostTries = std::max(mostTries, count);
        ++(AnyGivenUp(all) ? stuck : cleared);
    }
    Check(mostTries == kRaidTries, "generated raids: the most tries at a boss are the bound (" +
                                       std::to_string(mostTries) + ")");
    Check(broken == 0, "generated raids: every try counted, every raid ended (" + std::to_string(broken) + " wrong)");
    Check(stuck > 1000 && cleared > 500, "generated raids: stuck " + std::to_string(stuck) + ", cleared " +
                                             std::to_string(cleared));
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
    Check(LeavesOtherCopy(Whose::Bots, true) && LeavesOtherCopy(Whose::Other, false) &&
              !LeavesOtherCopy(person, true) && !LeavesOtherCopy(Whose::Other, true),
          "in another copy of the dungeon a bot leaves alone, unless a player is in its group");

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
    Check(DeathActs(regroup, true, false), "and one that runs back acts on it");
    Check(!DeathActs(first, true, true) && !DeathActs(first, true, false), "a recovery under way ends nothing");
}
}  // namespace

// The bodies that lie for one that raises itself (dungeons-4 WJ20b)
void RiserRules()
{
    using DcWipeRules::OnRiserHold;
    using DcWipeRules::RiserHold;
    uint32_t const wipe = 5000u;
    uint32_t const late = wipe + DcWipeRules::kBodyHoldMs;
    Check(OnRiserHold({false, false, true, false}, wipe, wipe) == RiserHold::Held, "riser: the bodies lie for it");
    Check(OnRiserHold({true, true, false, false}, wipe, wipe + 60000u) == RiserHold::Held, "riser: it raises them");
    Check(OnRiserHold({true, true, false, true}, wipe, wipe + 60000u) == RiserHold::Held, "riser: one stands already");
    Check(OnRiserHold({false, false, false, false}, wipe, wipe + 60000u) == RiserHold::RunBack,
          "riser: it released, or died before it raised anybody");
    Check(OnRiserHold({true, false, false, true}, wipe, wipe + 60000u) == RiserHold::RunBack,
          "riser: dead again beside one that cannot raise");
    Check(OnRiserHold({false, false, false, true}, wipe, wipe + 60000u) == RiserHold::Wipe &&
              OnRiserHold({false, false, true, true}, late, late) == RiserHold::Wipe,
          "riser: they stood and died again, a wipe of its own");
    Check(OnRiserHold({true, true, true, true}, wipe, late) == RiserHold::RunBack &&
              OnRiserHold({true, true, true, true}, wipe, late - 1u) == RiserHold::Held,
          "riser: the bound ends the hold");
    DcWipeHold hold;
    hold.risers = {7u, 9u};
    DcWipeRules::NoteStanding(hold, 9u);
    Check(!hold.raised, "riser: the riser itself stands, nobody is raised");
    DcWipeRules::NoteStanding(hold, 8u);
    Check(hold.raised, "riser: another stands");

    // Whom the risen one raises, and who helps: raisers first, then as ever
    std::vector<DcRezDecision::Member> members(5);
    for (DcRezDecision::Member& member : members)
        member.isBot = member.isDead = true;
    members[1].isTankRole = members[2].isHealerRole = members[2].canRezClass = members[4].canRezClass = true;
    Check(DcRezDecision::PickTarget(members) == 2 && DcRezDecision::PickTarget(members, true) == 2,
          "raise: the healer first either way");
    members[2].isDead = false;
    Check(DcRezDecision::PickTarget(members) == 1, "raise: then the tank");
    Check(DcRezDecision::PickTarget(members, true) == 4, "raise after a wipe: then the other raiser");
    DcRezDecision::Inputs in;
    in.raisersFirst = true;
    DcRezDecision::Result const first = DcRezDecision::Decide(in, members);
    Check(first.targetIdx == 4 && first.pairs == std::vector<std::pair<int, int>>{{2, 4}}, "raise after a wipe: pair");
    members[4].isDead = false;
    DcRezDecision::Result const both = DcRezDecision::Decide(in, members);
    Check(both.pairs == std::vector<std::pair<int, int>>{{2, 1}, {4, 0}}, "raise after a wipe: both raise");

    // Four orders, the owner (1) the tank, the healer (3) with a self-resurrection
    std::vector<Move> const wiped = {{0, Ev::Die}, {1, Ev::Die}, {2, Ev::Die}, {4, Ev::Die}, {3, Ev::Die}};
    auto const play = [&wiped](std::vector<Move> const& then)
    {
        Party party(1);
        for (Member& x : party.m)
            x.held = true;
        party.m[3].selfRes = true;
        std::vector<Move> moves = wiped;
        moves.insert(moves.end(), then.begin(), then.end());
        for (Move const& move : moves)
            party.Step(move.passMs, {{move.who, move.ev}}, {0, 1, 2, 3, 4});
        return party;
    };
    auto const running = [](Party const& party)
    {
        int ways = 0;
        for (Member const& x : party.m)
            ways += x.way.active ? 1 : 0;
        return ways;
    };
    Party const saved = play({{3, Ev::SelfRise, 60000u},
                              {4, Ev::Raise, 15000u},
                              {1, Ev::Raise, 15000u},
                              {0, Ev::Raise, 15000u},
                              {2, Ev::Raise, 15000u},
                              {0, Ev::None, 31000u}});
    Check(!saved.Wrong() && saved.retried && saved.wipes == 1 && saved.savedInside == 1 && !saved.ranBack,
          "riser: all back without a way back, the run goes on");
    auto const atOnce = [&wiped](int without)
    {
        Party party(1);
        party.without = without;
        party.m[3].selfRes = true;
        for (Member& x : party.m)
            x.held = true;
        for (Move const& move : wiped)
            if (move.who != 3)
                party.Step(1000u, {{move.who, Ev::Die}}, {0, 1, 2, 3, 4});
        party.Step(1000u, {{3, Ev::Die}, {3, Ev::SelfRise}}, {0, 1, 2, 3, 4});
        return party;
    };
    Party const quick = atOnce(0);
    Check(!quick.Wrong() && quick.wipes == 1 && quick.Run().wipeHold.riser && !running(quick),
          "riser: it stands before another body has seen the wipe, which counts all the same");
    Check(atOnce(8).decidedWrong > 0, "riser: without its own look that wipe is lost");
    Party const never = play({{0, Ev::None, 299000u}, {0, Ev::None, 2000u}});
    Check(!never.Wrong() && running(never) == 5 && never.wipes == 1, "riser: it never rises, all run back");
    Party const released = play({{3, Ev::Release, 60000u}});
    Check(!released.Wrong() && running(released) == 5 && released.m[3].pos == Pos::Ghost,
          "riser: it releases, all run back");
    Party const again = play({{3, Ev::SelfRise, 60000u}, {3, Ev::Die}});
    Check(!again.Wrong() && running(again) == 5 && again.wipes == 1,
          "riser: dead again before it raised anybody, all run back from the same wipe");
    Party const second = play({{3, Ev::SelfRise, 60000u}, {1, Ev::Raise, 15000u}, {1, Ev::Die}, {3, Ev::Die}});
    Check(!second.Wrong() && running(second) == 5 && second.wipes == 2 && second.Run().wipeHold.endsRun,
          "riser: the party dies during the raise, a second wipe at the place");
}

// The record of the members away and the party's answer (dungeons-4 WJ1a), case by case
void AwayRules()
{
    using namespace DcWipeRules;
    using P = DcWipeRules::Party;
    using A = DcWipeRules::Answer;
    uint32_t const t = 5000u;
    Standing const tank{1u, true, true, false};
    Standing const healer{2u, true, false, true};
    Standing const third{3u, true, false, false};
    Standing const fourth{4u, true, false, false};
    AwayRecord record;
    Check(PartyAnswer(P::Bots, record, {third}, t) == A::GoOn, "no row: a small party goes on, whoever stands here");
    SetsOut(record, 5u, false, t);
    Check(PartyAnswer(P::Bots, record, {tank, healer, third, fourth}, t + kRecoveryMs - 1u) == A::Wait,
          "one on its way: wait");
    Check(PartyAnswer(P::Bots, record, {tank, healer, third, fourth}, t - 1u) == A::Wait,
          "a row younger than the reader's clock: wait");
    Check(PartyAnswer(P::Bots, record, {tank, healer, third, fourth}, t + kRecoveryMs) == A::GoOn,
          "past the bound with the tank, the healer and two others: go on");
    Settle(record, 5u, Away::GaveUp);
    Check(PartyAnswer(P::Bots, record, {tank, healer, third, fourth}, t) == A::GoOn, "it gave up: go on with four");
    Check(PartyAnswer(P::Bots, record, {tank, healer, third}, t) == A::Leave, "it gave up, three here: leave");
    Check(PartyAnswer(P::Bots, record, {tank, third, fourth, Standing{6u, true, false, false}}, t) == A::Leave,
          "no healer: leave");
    Check(PartyAnswer(P::Bots, record, {healer, third, fourth, Standing{6u, true, false, false}}, t) == A::Leave,
          "no tank: leave");
    Check(PartyAnswer(P::Person, record, {tank}, t) == A::GoOn, "a person's party never leaves by itself");
    Check(PartyAnswer(P::Bots, record, {tank, Standing{5u, false, false, true}}, t) == A::GoOn,
          "it walked in again and lies here: not away");
    Check(!OwnerGone(P::Bots, record), "a member gave up: the owner may come");
    // A member out of the group is not coming; one that was back is no loss of a way back
    SetsOut(record, 4u, false, t);
    SetsOut(record, 3u, false, t);
    Settle(record, 3u, Away::Back);
    LeavesGroup(record, 4u);
    LeavesGroup(record, 3u);
    Check(record.rows.size() == 3 && record.rows[1].state == Away::GaveUp && record.rows[2].state == Away::Back,
          "out of the group: on its way becomes gone, back stays");
    // The owner
    SetsOut(record, 1u, true, t);
    SetsOut(record, 2u, true, t);
    Settle(record, 1u, Away::GaveUp);
    Check(!OwnerGone(P::Bots, record), "an earlier owner gave up: the run's owner may come");
    Settle(record, 2u, Away::GaveUp);
    Check(OwnerGone(P::Bots, record) && !OwnerGone(P::Person, record), "the owner gave up: gone, not beside a person");
    DcAwayOwner const marker{7u, t, false};
    Check(OwnerMayCome(marker, false, 7u, t) && !OwnerMayCome(marker, true, 7u, t) &&
              AwayGoesOn(false, true, {&marker}, 7u, t) == 0u,
          "an owner that is gone ends the wait at once, whatever the markers say");
    // The run over, and a new one in the same instance
    SetsOut(record, 5u, false, t);
    record.over = true;
    Check(OwnerGone(P::Bots, record), "the run over: nobody waits");
    Check(TurnsBack(P::Bots, true, true) && TurnsBack(P::Other, false, false) && !TurnsBack(P::Bots, true, false) &&
              !TurnsBack(P::Person, true, true),
          "a ghost turns back once its run is over or its party gone, never in a person's party");
    RunBegins(record);
    Check(!record.over && !OwnerGone(P::Bots, record) && record.rows.size() == 1 && record.rows[0].member == 5u,
          "a new run misses only who is on its way still");
    Settle(record, 5u, Away::GaveUp);
    RunBegins(record);
    Check(record.rows.size() == 1, "a run that moves to another tank keeps the rows");
    Check(PartyAnswer(P::Bots, record, {tank}, t) == A::Leave && PartyAnswer(P::Other, record, {tank}, t) == A::GoOn,
          "a player that joined: the party leaves no more by itself");
    // The owner left the instance (dungeons-4 WJ1b)
    Check(!OwnerLeft(P::Bots, record, t), "a run that goes on: nobody follows out");
    record.over = true;
    Check(!OwnerLeft(P::Bots, record, t), "another end: nobody follows out");
    record.ownerLeftMs = t;
    Check(OwnerLeft(P::Bots, record, t) && OwnerLeft(P::Bots, record, t - 1u) &&
              OwnerLeft(P::Bots, record, t + kOwnerLeftMs - 1u) && !OwnerLeft(P::Bots, record, t + kOwnerLeftMs),
          "the owner left: the others follow, an old mark sends nobody out");
    Check(!OwnerLeft(P::Person, record, t) && !OwnerLeft(P::Other, record, t), "never beside a player");
    RunBegins(record);
    Check(!OwnerLeft(P::Bots, record, t), "a new run in the instance");
    // What a wait holds: the rungs to a fight, never the ones to rest, loot, raise or fight back
    for (char const* held : {"pull", "advance", "engage trash", "engage boss", "room clear", "run event",
                             "objective arrive", "clear stalled"})
        Check(GoesToFight(std::string("dungeon clear ") + held) && !GoesToFight(held), held);
    for (char const* free : {"dungeon clear pull maneuver", "dungeon clear run event combat", "dungeon clear rez party",
                             "dungeon clear wipe recovery", "dungeon clear hand in", "dungeon clear leader assist",
                             "dungeon clear", "eat", "loot", ""})
        Check(!GoesToFight(free), free);
}

int main()
{
    PersonRules();
    PersonRaise();
    AwayRules();
    RiserRules();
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

    // A marker past its bound (dungeons WJ1c): the owner on the map renews it, else a later stamp is taken over.
    {
        uint32_t const late = wipe + DcWipeRules::kRecoveryMs;
        DcAwayOwner const older{7u, wipe + 1000u, false};
        DcAwayOwner const newer{7u, wipe + 2000u, false};
        DcAwayOwner const elsewhere{8u, wipe + 3000u, false};
        DcAwayOwner const none;
        Check(DcWipeRules::AwayGoesOn(true, true, {}, 7u, late) == late, "the owner on the map: the wait starts anew");
        Check(DcWipeRules::AwayGoesOn(false, false, {&older, &newer, &elsewhere, &none}, 7u, late) == wipe + 2000u,
              "another member waits for a later death: its stamp, the latest of this instance");
        Check(DcWipeRules::AwayGoesOn(false, false, {&elsewhere, &none}, 7u, late) == 0u &&
                  !DcWipeRules::AwayGoesOn(false, false, {&older}, 7u, wipe + 1000u + DcWipeRules::kRecoveryMs),
              "nobody knows better: the wait is over");
        // A member risen without the owner: the latest stamp of its own way, its map's and its marker
        DcAwayOwner riser;
        DcWipeRules::WaitForOwner(riser, 7u, 0u, wipe + 500u, late, true);
        Check(riser.instanceId == 7u && riser.sinceMs == wipe + 500u && riser.wiped,
              "nothing known: it waits from its own way back's start");
        DcWipeRules::WaitForOwner(riser, 7u, wipe + 2000u, wipe + 1000u, late, false);
        Check(riser.sinceMs == wipe + 2000u && !riser.wiped, "the map knows of a later death: its stamp, marked anew");
        DcWipeRules::WaitForOwner(riser, 7u, wipe + 100u, wipe + 1000u, late, false);
        Check(riser.sinceMs == wipe + 2000u, "its own marker is the latest: it stays");
        DcWipeRules::WaitForOwner(riser, 8u, 0u, wipe + 1000u, late, false);
        Check(riser.instanceId == 8u && riser.sinceMs == wipe + 1000u, "another instance's marker does not count");
        DcWipeHold rests;
        Check(!DcWipeRules::HoldGoesOn(rests), "no hold: the owner back from its own way goes on");
        rests.active = rests.endsRun = true;
        rests.sinceMs = wipe;
        rests.allBackSinceMs = wipe + 5u;
        Check(DcWipeRules::HoldGoesOn(rests) && rests.endsRun && rests.sinceMs == wipe && !rests.allBackSinceMs,
              "a hold goes on, keeps its bound and its end, and waits for all anew");
    }

    // The party's death while the owner is away (dungeons WD23-ii). WD22's party (ws-289-1-r2): members 0 and 1
    // die and release, the owner (2) dies and releases, 3 lies held for the raiser 4, 4 dies last (nobody alive: the
    // marks), 4 and 3 release, 1 rises (nobody alive inside), then 0 (only 1 alive, marked), then the owner.
    {
        std::vector<Move> const wd22 = {{0, Ev::Die},     {0, Ev::Release}, {1, Ev::Die},  {1, Ev::Release},
                                        {2, Ev::Die},     {2, Ev::Release}, {3, Ev::Die},  {4, Ev::Die},
                                        {4, Ev::Release}, {3, Ev::Release}, {1, Ev::Rise}, {0, Ev::Rise},
                                        {2, Ev::Rise},    {4, Ev::Rise},    {3, Ev::Rise}};
        Party const party = Play(2, wd22);
        Check(party.diedAll && party.wipes == 1 && !party.Wrong(),
              "WD22's order: the second riser beside a marked first one is marked too, the owner decides the wipe");
        // The same, with the owner risen but not yet ticked while the two inside tick: their marks stay until the
        // owner's rise has read them.
        std::vector<std::vector<std::size_t>> ticks(wd22.size(), std::vector<std::size_t>{0, 1, 2, 3, 4});
        ticks[12] = {0, 1};
        Party const late = Play(2, wd22, 0, ticks);
        Check(late.diedAll && late.wipes == 1, "the owner's tick after the members': the wipe is still decided");
        // A member that lived through the owner's absence: no wipe.
        Party const lone =
            Play(2, {{2, Ev::Die}, {2, Ev::Release}, {0, Ev::Die}, {0, Ev::Release}, {0, Ev::Rise}, {2, Ev::Rise}});
        Check(!lone.diedAll && lone.wipes == 0 && !lone.Wrong(), "members alive throughout: no wipe");
    }

    // WJ1c's four orders: each goes wrong without its rule.
    {
        std::vector<Move> const wiped = {{1, Ev::Die},     {2, Ev::Die},     {3, Ev::Die},     {4, Ev::Die},
                                         {0, Ev::Die},     {0, Ev::Release}, {1, Ev::Release}, {2, Ev::Release},
                                         {3, Ev::Release}, {4, Ev::Release}};
        auto const after = [](std::vector<Move> moves, std::vector<Move> const& more)
        {
            moves.insert(moves.end(), more.begin(), more.end());
            return moves;
        };
        // 1: a member risen before the owner after a shared wipe, and dead again before it comes
        std::vector<Move> const first = after(wiped, {{1, Ev::Rise}, {1, Ev::Die}, {1, Ev::Release}, {0, Ev::Rise}});
        Party const blind = Play(0, first, 1);
        Party const waits = Play(0, first);
        Check(blind.blind && blind.stock,
              "order 1 without its rule: the member knows of no owner, its body goes stock");
        Check(!waits.Wrong() && waits.wipes == 1, "order 1: it waits for the owner and runs back once more");
        // 2: the owner dies once more while the party regroups, and is back before the others
        std::vector<Move> const second =
            after(wiped, {{0, Ev::Rise}, {1, Ev::Rise}, {0, Ev::Die}, {0, Ev::Release}, {0, Ev::Rise}, {2, Ev::Rise}});
        Check(Play(0, second, 2).early == 1, "order 2 without its rule: the run goes on with members missing");
        Party const regroups = Play(0, second);
        Check(!regroups.Wrong() && regroups.Run().wipeHold.active && !regroups.retried, "order 2: the regroup goes on");
        Party const all = Play(0, after(second, {{3, Ev::Rise}, {4, Ev::Rise}, {0, Ev::None, 31000u}}));
        Check(!all.Wrong() && all.retried, "order 2: all back and rested, it tries again");
        // 3: a member back just before its own bound, beside the body of an owner that died later
        std::vector<Move> const third = {
            {1, Ev::Die}, {1, Ev::Release}, {0, Ev::Die, 580000u}, {1, Ev::Rise, 10000u}, {1, Ev::None, 20000u}};
        Check(Play(0, third, 3).lost == 1, "order 3 without its rule: it leaves beside its owner");
        Party const stays = Play(0, third);
        Check(!stays.Wrong() && !stays.m[1].exit, "order 3: the owner lies here, it goes on waiting");
        std::vector<Move> const released = {{1, Ev::Die},          {1, Ev::Release},
                                            {0, Ev::Die, 580000u}, {0, Ev::Release, 1000u},
                                            {1, Ev::Rise, 10000u}, {1, Ev::None, 20000u}};
        Party const told = Play(0, released);
        Check(!told.Wrong() && !told.m[1].exit && told.m[1].away.sinceMs == told.m[2].away.sinceMs,
              "order 3, the owner released: the member takes over the later stamp of one that saw it die");
        // 4: a member risen in another copy of the dungeon
        std::vector<Move> const fourth = {{1, Ev::Die}, {1, Ev::Release}, {1, Ev::RiseElsewhere}};
        Check(Play(0, fourth, 4).stranded == 1, "order 4 without its rule: it stands there without a way out");
        Check(!Play(0, fourth).Wrong(), "order 4: it leaves that copy");
    }
    {
        Sweep const sweep = Generated(30000);
        std::cout << "generated: " << sweep.orderings << " orderings, " << sweep.diedAll << " all dead, " << sweep.again
                  << " with a second death, " << sweep.together << " double steps, " << sweep.ownerGaveUp
                  << " owners gave up, " << sweep.retried << " tried again, " << sweep.elsewhere << " in another copy, "
                  << sweep.untold << " bodies past their bound untold\n";
        Check(sweep.diedAll > 5000 && sweep.orderings - sweep.diedAll > 1000 && sweep.together > 5000 &&
                  sweep.again > 5000 && sweep.ownerGaveUp > 2000 && sweep.retried > 500 && sweep.elsewhere > 500,
              "the generator covers wiped parties and others, second deaths, owners that give up and new tries");
        std::string const first = " (first: " + sweep.firstWrong + ")";
        Check(sweep.decidedWrong == 0,
              "generated: one wipe decision per party death, else none: " + std::to_string(sweep.decidedWrong) + first);
        Check(sweep.stock == 0, "generated: no body of a live run goes stock: " + std::to_string(sweep.stock) + first);
        Check(sweep.untold < 8, "generated: hardly a body is past its bound untold: " + std::to_string(sweep.untold));
        Check(sweep.blind == 0,
              "generated: every member inside knows of its owner: " + std::to_string(sweep.blind) + first);
        Check(sweep.lost == 0, "generated: nobody leaves beside its owner: " + std::to_string(sweep.lost) + first);
        Check(sweep.early == 0, "generated: no try with a member missing: " + std::to_string(sweep.early) + first);
        Check(sweep.stranded == 0,
              "generated: nobody stays without a way out: " + std::to_string(sweep.stranded) + first);
        std::cout << "answers: " << sweep.answers[0] << " go on, " << sweep.answers[1] << " wait, " << sweep.answers[2]
                  << " leave; " << sweep.loggedOut << " logged out\n";
        Check(sweep.answers[0] > 5000 && sweep.answers[1] > 5000 && sweep.answers[2] > 5000 && sweep.loggedOut > 1000,
              "the generator reaches every answer and ghosts that log out");
        Check(sweep.answered == 0, "generated: the answer is right: " + std::to_string(sweep.answered) + first);
        Check(sweep.waitsOn == 0,
              "generated: nobody waits for an owner that is not coming: " + std::to_string(sweep.waitsOn) + first);
        Check(sweep.walksIn == 0,
              "generated: no ghost walks into an ended run: " + std::to_string(sweep.walksIn) + first);
        Check(Generated(5000, 5).waitsOn && Generated(5000, 6).walksIn,
              "the generator reaches a wait and a walk in without WJ1a's rules");
        // Without a riser nothing differs: no hold, and the same orders as before it was there
        Check(!sweep.holds && !sweep.unheld, "generated: no riser, no hold");
        Sweep const risers = Generated(30000, 0, true);
        std::cout << "risers: " << risers.holds << " holds, " << risers.savedInside << " saved inside, "
                  << risers.ranBack << " ran back, " << risers.untold << " untold\n";
        Check(risers.holds > 3000 && risers.savedInside > 200 && risers.ranBack > 2000,
              "the generator covers holds that end either way");
        Check(!risers.decidedWrong && !risers.stock && !risers.blind && !risers.lost && !risers.early &&
                  !risers.stranded && !risers.answered && !risers.waitsOn && !risers.walksIn && !risers.unheld,
              "generated risers: every order is right, wrong " + std::to_string(risers.decidedWrong) + "/" +
                  std::to_string(risers.stock) + "/" + std::to_string(risers.blind) + "/" +
                  std::to_string(risers.lost) + "/" + std::to_string(risers.early) + "/" +
                  std::to_string(risers.stranded) + "/" + std::to_string(risers.answered) + "/" +
                  std::to_string(risers.waitsOn) + "/" + std::to_string(risers.walksIn) + "/" +
                  std::to_string(risers.unheld) + " (first: " + risers.firstWrong + ")");
        Check(Generated(5000, 0, true, true).unheld > 0, "the generator reaches a hold without its bound");
        Check(Generated(5000, 7, true).blind > 0, "the generator reaches an owner that leaves the others in its hold");
        // The generator finds each of the four without its rule
        Sweep const one = Generated(5000, 1);
        Sweep const two = Generated(5000, 2);
        Sweep const three = Generated(5000, 3);
        Sweep const four = Generated(5000, 4);
        std::cout << "without a rule: " << one.blind << " blind, " << one.stranded << " stranded, " << two.early
                  << " early, " << three.lost << " lost, " << four.stranded << " in a copy\n";
        Check(one.blind && one.stranded && two.early && three.lost && four.stranded,
              "the generator reaches each of the four orders");
    }

    RaidRunsBack();
    RaidTries();
    RunInRecord();

    std::cout << "dc-wipe-rules: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
