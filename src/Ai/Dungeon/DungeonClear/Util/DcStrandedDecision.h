/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSTRANDEDDECISION_H
#define _PLAYERBOT_DCSTRANDEDDECISION_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

// Pure decision kernel for the stranded-member recovery failsafe. The dominant
// way a run stalls now is a party member falling THROUGH the world geometry (or
// wedging somewhere the navmesh can't recover from): it drifts out of range, the
// between-pulls spread gate then holds the tank forever waiting for it to catch
// up, and the whole run freezes with nothing to do about it. Follow-tank keeps
// re-issuing a path that can never close the gap, so the deadlock is permanent.
//
// This kernel answers, from the run's no-progress clock plus a plain snapshot of
// each same-map member's distance to the tank: should the leader teleport the
// stuck member(s) to itself right now, and which members?
//
// Three guards, in order:
//   1. The run must have shown NO sign of progress for noProgressTimeoutMs. The
//      GLUE (DcStrandedRecovery) owns that clock on DcRunState::progressMs,
//      re-stamping it on any sign of life (a boss/objective completed, the tank
//      closing on the next anchor); a FIGHT re-arms it too, so a legitimately
//      slow pull or a long fight never trips the failsafe. The kernel only
//      compares. "Fight" is engagement (a victim / attackers), never the bare
//      combat flag — a hostile area aura sets that flag with nothing aggroed, and
//      keying on it made this failsafe permanently inert exactly when the run
//      needed it (see DcCombatFlag).
//   2. At least one BOT member must be stranded beyond maxSpread of the tank.
//      That threshold is NOT simply PartyMaxSpread: the glue passes whatever the
//      tank's advance gate is really enforcing (see RescueSpread below), because
//      a rescue looser than the gate it exists to unblock is a permanent stall.
//      A camp-anchored gate adds its own test beside it — past the gate's spread
//      of the CAMP (see IsStranded). A human is never relocated (player agency); dead members are the rez
//      recovery's job.
//   3. That member has itself been out of range for the whole window (NoteOut): only its own move ends that
//      time, not the leader coming to it.
//      The clocks above are the run's: a member that fell behind a second before
//      one of them ran out is not stuck, it walks (groups-4 GD.12).
//
// Extracted engine-free so it is unit-testable in isolation, mirroring
// DcRezDecision / DcSmartRestDecision. Header-only; nothing here touches a
// Player/Unit/context, so no game headers are needed.

namespace DcStrandedDecision
{
    // The distance past which this failsafe calls a member STRANDED.
    //
    // This used to be PartyMaxSpread alone, and that opened a DEAD BAND against
    // the gate the rescue exists to unblock. GetSpreadGate does not always
    // enforce the setting: on a SEALED-ENCOUNTER final approach it overrides it
    // with the row's musterSpread (10yd on all three rows) measured against the
    // TANK, because the boss's room locks the instant the fight starts and the
    // party has to cross the threshold with the tank. A straggler in
    // (musterSpread, PartyMaxSpread] then fails the advance gate while sitting
    // inside the rescue's own threshold: the tank yields "party not ready — out
    // of range" forever and the rescue never looks at it.
    //
    // Live (tr-20260831-164201-61, Gundrak heroic): nine of ten objectives done,
    // party healthy and out of combat, healer 24.5yd from the tank on Gal'darah's
    // approach. Gate 10 (SealedEncounterRegistry row 604/29306), setting 25 —
    // 10 < 24.5 <= 25. 3174 consecutive party-not-ready yields, ~300/minute for
    // ten minutes, then the 600s no-progress watchdog killed a run that was one
    // boss from finishing.
    //
    // MIN, never max, and only when the gate is TANK-ANCHORED. Taking the min
    // means this can only ever become STRICTER than the old behaviour, never
    // laxer: a waived gate (100000 while a pull maneuver holds) and the ordinary
    // tank-anchored gate (== the setting) both leave it exactly where it was.
    // And the anchor test is load-bearing, not tidy — in pull mode the gate is
    // measured from the CAMP while this rescue measures from the TANK, so
    // borrowing that radius would compare a distance to one origin against a
    // radius sized for another and could yank a member who is correctly set at
    // its camp. Same lesson as the party-gate ring: match the ORIGIN and the
    // RADIUS, or match neither.
    inline float RescueSpread(float partySpread, float leaderGateSpread, bool gateIsTankAnchored)
    {
        if (!gateIsTankAnchored || leaderGateSpread <= 0.0f)
            return partySpread;
        return leaderGateSpread < partySpread ? leaderGateSpread : partySpread;
    }

    // One same-map group member, snapshotted by the glue.
    struct Member
    {
        bool  isBot = false;       // has a PlayerbotAI to drive (only bots teleport)
        bool  isAlive = false;     // dead members belong to the rez recovery, not here
        bool  onMap = false;       // same map/instance as the tank
        bool  isTank = false;      // the reference we teleport TO; never itself moved
        float distToTank = 0.0f;   // tank->GetDistance(member)
        float distToGate = -1.0f;  // member->GetDistance(camp) when the gate is camp-anchored; < 0 = n/a
        bool  inWater = false;     // it swims
        bool  waits = false;       // told to "wait here" (groups-4 GD.1): left where it is, however far the run goes
        std::uint64_t id = 0;      // who it is, for NoteOut
        std::uint32_t outMs = 0;   // how long a stray's time out of range has run (NoteOut)
        float x = 0.0f;            // where it stands
        float y = 0.0f;
        float z = 0.0f;
    };

    // Since when one member is a stray.
    struct OutSince
    {
        std::uint64_t id = 0;
        std::uint32_t sinceMs = 0;
        float x = 0.0f;  // where it stood when the time began
        float y = 0.0f;
        float z = 0.0f;
    };

    struct Inputs
    {
        bool          enabled = true;             // DungeonClear.StrandedRecovery
        std::uint32_t nowMs = 0;
        std::uint32_t lastProgressMs = 0;         // clock; 0 = unarmed (no verdict yet)
        std::uint32_t noProgressTimeoutMs = 60000;   // StrandedRecoveryNoProgressSecs * 1000
        bool          partyEngaged = false;      // a real fight (not the bare flag)
        float         maxSpread = 25.0f;          // out-of-range threshold; see RescueSpread
        float         gateSpread = 0.0f;          // camp-anchored gate's own spread; 0 = no camp test
        std::uint32_t strandedSinceMs = 0;        // the wait's own clock (NextStrandedSince); 0 = no stray
        bool          anchorEngaged = false;      // the anchor itself fights (not a member far off)
    };

    struct Result
    {
        bool             recover = false;   // teleport the strays this tick
        std::vector<int> strandedIdx;       // members to teleport (indices into the snapshot)
        bool             byBound = false;   // the wait's bound fired, not the no-progress clock
    };

    // EVERY WAIT ENDS (dungeons WDL3, a healer left behind in Deadmines). The no-progress clock above is re-armed
    // by any sign of life: a fight anywhere in the party, a kill that clears an anchor, the tank closing on its
    // point. Each re-arm is right on its own, but together they can keep the clock young for as long as the run
    // lasts while the tank's advance gate waits on one member out of range: the tank held "waiting on <healer>
    // (out of range)" for 17 minutes and the failsafe never fired. So the wait has a clock of its own that nothing
    // but the member's own move re-arms: a member's time starts on the first tick it is stranded outside the anchor's
    // own fight, and ends when it moves on (MovedOn) or the anchor fights (the healer standing back in a fight is no
    // stray). The wait's clock is the oldest of the current strays' times.
    // Past kWaitBoundFactor x the no-progress window the strays are recovered as the clock would have done.
    constexpr std::uint32_t kWaitBoundFactor = 2;

    // Why the no-progress clock was last re-armed while a member was stranded (the recovery's line names it).
    enum class Rearm : std::uint8_t
    {
        None = 0,
        AnchorFight = 1,
        MemberFight = 2,
        Progress = 3,
        Water = 4,
    };

    inline char const* RearmWord(Rearm why)
    {
        switch (why)
        {
            case Rearm::AnchorFight:
                return "the tank's fight";
            case Rearm::MemberFight:
                return "a member's fight";
            case Rearm::Progress:
                return "progress";
            case Rearm::Water:
                return "the water";
            default:
                return "nothing";
        }
    }

    // A time's first tick, one tick on: 0 while not stranded or the anchor fights, else the first tick of this
    // stretch (kept), never 0 once armed.
    inline std::uint32_t NextStrandedSince(std::uint32_t sinceMs, bool anyStray, bool anchorEngaged,
                                           std::uint32_t nowMs)
    {
        if (!anyStray || anchorEngaged)
            return 0;
        if (sinceMs != 0)
            return sinceMs;
        return nowMs ? nowMs : 1;
    }

    // One member's distances against the bounds (IsStray holds who is asked at all).
    //
    // Two origins, each with its OWN radius — never one origin's distance against
    // the other's radius (see RescueSpread). Past maxSpread of the tank is the
    // original test. Past gateSpread of the CAMP is the camp-anchored gate's own
    // test, mirrored: in pull mode the advance gate holds the tank until every
    // member is within its spread of the camp, so a member out past that but still
    // inside maxSpread of the tank failed the gate forever while this rescue read
    // it as in range. Live (sk-20261019-003633, Emperor's throne room, three runs):
    // the camp 14yd from the tank — far too close for the stale-camp fallback —
    // and the member 29.6-40yd from it but 14-23yd from the tank, its walk back to
    // the camp refused (no route off a balcony) or latched RAN AWAY; the tank held
    // "Waiting on Zesh (out of range)" until the 900s watchdog. The teleport lands
    // the member at the tank, which a live camp keeps within its standoff of the
    // camp, and Recover then re-anchors the camp onto walked ground.
    inline bool IsStranded(float distToTank, float distToGate, float maxSpread, float gateSpread)
    {
        if (distToTank > maxSpread)
            return true;
        return gateSpread > 0.0f && distToGate >= 0.0f && distToGate > gateSpread;
    }

    // A bot member stranded now (alive, on the map, not the anchor), for however long.
    inline bool IsStray(Member const& m, float maxSpread, float gateSpread)
    {
        return !m.isTank && m.isBot && m.isAlive && m.onMap && !m.waits &&
               IsStranded(m.distToTank, m.distToGate, maxSpread, gateSpread);
    }

    // The strays among the members, whichever clock asks.
    inline std::vector<int> Strays(Inputs const& in, std::vector<Member> const& members)
    {
        std::vector<int> idx;
        for (std::size_t i = 0; i < members.size(); ++i)
            if (IsStray(members[i], in.maxSpread, in.gateSpread))
                idx.push_back(static_cast<int>(i));
        return idx;
    }

    // A member that walked this far from where its time began has moved (awareness-9 BE1a).
    constexpr float kMovedYards = 10.0f;

    template <typename A, typename B>
    inline float Apart(A const& a, B const& b)
    {
        float const dx = a.x - b.x;
        float const dy = a.y - b.y;
        float const dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    // Does this member's time out of range, begun where `began` says, end now? Only by its own move: 10 yd or more,
    // or back in range by a walk of its own, which is when it would still be out had it stayed where it began. The
    // leader coming to it ends nothing: it would leave again and the count start over, for as long as it went on.
    inline bool MovedOn(Inputs const& in, Member const& m, OutSince const& began, Member const* tank)
    {
        if (Apart(m, began) >= kMovedYards)
            return true;
        if (!tank || IsStray(m, in.maxSpread, in.gateSpread))
            return false;
        return m.distToTank + Apart(began, *tank) - Apart(m, *tank) > in.maxSpread;
    }

    // Each member's own time out of range, one tick on. `out` keeps, for every member that was a stray and has not
    // moved on since (MovedOn), when and where that began; the anchor's own fight ends all, as does a member's
    // death, map or "wait here". Every stray's `outMs` is filled in from it. Returns the wait's clock: the first
    // tick of the longest-running stray, 0 while there is no stray.
    inline std::uint32_t NoteOut(Inputs const& in, std::vector<Member>& members, std::vector<OutSince>& out)
    {
        Member const* tank = nullptr;
        for (Member const& m : members)
            if (m.isTank)
                tank = &m;

        std::uint32_t waitSince = 0;
        std::vector<OutSince> next;
        for (Member& m : members)
        {
            m.outMs = 0;
            if (in.anchorEngaged || m.isTank || !m.isBot || !m.isAlive || !m.onMap || m.waits)
                continue;
            bool const stray = IsStray(m, in.maxSpread, in.gateSpread);
            auto const known = std::find_if(out.begin(), out.end(), [&m](OutSince const& o) { return o.id == m.id; });
            bool const kept = known != out.end() && !MovedOn(in, m, *known, tank);
            if (!kept && !stray)
                continue;
            OutSince const entry =
                kept ? *known : OutSince{m.id, NextStrandedSince(0, true, false, in.nowMs), m.x, m.y, m.z};
            next.push_back(entry);
            if (!stray)
                continue;
            m.outMs = kept ? in.nowMs - entry.sinceMs : 0;
            if (waitSince == 0 || in.nowMs - entry.sinceMs > in.nowMs - waitSince)
                waitSince = entry.sinceMs;
        }
        out = std::move(next);
        return waitSince;
    }

    inline std::uint32_t OutFor(std::vector<OutSince> const& out, std::uint64_t id, std::uint32_t nowMs)
    {
        for (OutSince const& o : out)
            if (o.id == id)
                return nowMs - o.sinceMs;
        return 0;
    }

    // May this member be moved, whichever clock has run out: a stray for the whole window itself. Decide and the
    // glue's Recover both ask this.
    inline bool IsTaken(Member const& m, float maxSpread, float gateSpread, std::uint32_t windowMs)
    {
        return IsStray(m, maxSpread, gateSpread) && m.outMs >= windowMs;
    }

    // After a rescue: the members moved begin anew, and the others keep their times, so the bound holds for each.
    // Returns the oldest time kept, 0 when none is (the next NoteOut gives the wait's clock again).
    inline std::uint32_t SinceAfterRescue(std::vector<OutSince>& out, std::vector<std::uint64_t> const& movedIds,
                                          std::uint32_t nowMs)
    {
        std::uint32_t since = 0;
        std::vector<OutSince> left;
        for (OutSince const& o : out)
        {
            if (std::find(movedIds.begin(), movedIds.end(), o.id) != movedIds.end())
                continue;
            left.push_back(o);
            if (since == 0 || nowMs - o.sinceMs > nowMs - since)
                since = o.sinceMs;
        }
        out = std::move(left);
        return since;
    }

    // Does the party's way lead through water: the anchor swims, or a stray (`strays`, from Strays)? The no-progress
    // clock reads the anchor's distance to its boss, and a swim out of a pool or round a walkway brings it no nearer
    // while the party moves: members one second out of range were pulled out of the water (water-movement WM17b). So
    // the clock starts anew there and the wait's own bound alone ends it. On dry land nothing changes.
    inline bool SwimsApart(std::vector<Member> const& members, std::vector<int> const& strays)
    {
        for (Member const& m : members)
            if (m.isTank && m.inWater)
                return true;
        for (int const i : strays)
            if (members[static_cast<std::size_t>(i)].inWater)
                return true;
        return false;
    }

    // The verdict. Returns recover=false (no strays) whenever the feature is off or the timeout disabled, neither
    // clock has run out, or no stray has itself been out for the window (IsTaken). The clocks: the no-progress clock
    // (armed, no fight in the party, past the window; see the header comment) and the wait's own (kWaitBoundFactor).
    inline Result Decide(Inputs const& in, std::vector<Member> const& members)
    {
        Result r;

        if (!in.enabled || in.noProgressTimeoutMs == 0)
            return r;

        // Wrap-safe elapsed compares (the glue passes getMSTime() stamps of one monotonic clock).
        bool const stale = !in.partyEngaged && in.lastProgressMs != 0 &&
                           in.nowMs - in.lastProgressMs >= in.noProgressTimeoutMs;
        bool const waitedOut = !in.anchorEngaged && in.strandedSinceMs != 0 &&
                               in.nowMs - in.strandedSinceMs >= in.noProgressTimeoutMs * kWaitBoundFactor;
        if (!stale && !waitedOut)
            return r;

        for (std::size_t i = 0; i < members.size(); ++i)
            if (IsTaken(members[i], in.maxSpread, in.gateSpread, in.noProgressTimeoutMs))
                r.strandedIdx.push_back(static_cast<int>(i));
        r.recover = !r.strandedIdx.empty();
        r.byBound = r.recover && !stale;
        return r;
    }
}

#endif  // _PLAYERBOT_DCSTRANDEDDECISION_H
