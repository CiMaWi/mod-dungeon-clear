/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCHOLDTRACERULES_H
#define _PLAYERBOT_DCHOLDTRACERULES_H

#include <cstdint>

// WHAT HOLDS THE LEADER (dungeons WF1a), game-free; pinned by tests/dc-hold-trace-rules-selftest.cpp.
//
// The driver's gates are asked in many places and answer at DEBUG, so a lab's log shows a party that stands and not why.
// GateOf names the first gate that holds the leader, in the order his ladder asks them, from reads the caller took;
// Step says when a line is due: on a change of the gate, of his engine or of what holds a member in combat. The trace
// decides nothing.
namespace DcHoldTraceRules
{
enum class Gate : uint8_t
{
    Free,      // no gate: the ladder drives
    Fight,     // a member fights something that is not evading (DcCombatFlag::AnyPartyEngagement)
    Engine,    // no such fight, but the leader's combat engine runs: the driving ladder has no ticks
    Grace,     // flagged with no such fight, inside the grace before the ladder may drive
    Scout,     // his combat flag came up while scouting: the party is held passive for the drag-back
    Regroup,   // a pull maneuver holds the party at its camp
    Rez,       // a dead member is waited for
    HandIn,    // a member hands in a quest
    Loot,      // somebody loots
    Rest,      // the party is not ready: health, mana or distance
    Away,      // a member is on its way back into the instance (DcWipeRules::Answer::Wait)
};

inline char const* GateWord(Gate gate)
{
    switch (gate)
    {
        case Gate::Free:
            return "none";
        case Gate::Fight:
            return "fight";
        case Gate::Engine:
            return "combat-engine";
        case Gate::Grace:
            return "grace";
        case Gate::Scout:
            return "scout";
        case Gate::Regroup:
            return "regroup";
        case Gate::Rez:
            return "rez";
        case Gate::HandIn:
            return "hand-in";
        case Gate::Loot:
            return "loot";
        case Gate::Rest:
            return "rest";
        case Gate::Away:
            return "member_away";
    }
    return "?";
}

struct Reads
{
    bool leaderFlagged = false;  // the leader's own combat flag
    bool partyEngaged = false;
    bool combatEngine = false;
    bool graceOver = false;      // the ladder's own grace latch ran out
    bool scoutHold = false;
    bool maneuver = false;
    bool rez = false;
    bool handIn = false;
    bool loot = false;
    bool partyReady = true;
    bool away = false;
};

inline Gate GateOf(Reads const& in)
{
    if (in.leaderFlagged && in.partyEngaged)
        return Gate::Fight;
    if (in.combatEngine)
        return Gate::Engine;
    if (in.scoutHold)
        return Gate::Scout;
    if (in.leaderFlagged && !in.graceOver)
        return Gate::Grace;
    if (in.maneuver)
        return Gate::Regroup;
    if (in.rez)
        return Gate::Rez;
    if (in.handIn)
        return Gate::HandIn;
    if (in.loot)
        return Gate::Loot;
    if (!in.partyReady)
        return Gate::Rest;
    if (in.away)
        return Gate::Away;
    return Gate::Free;
}

// How a member's combat flag is held. Only Spot tells its creature apart in the digest: an ordinary fight changes its
// holders all the time, and that is no news.
enum class Held : uint8_t
{
    Clear,    // not in combat
    Fight,    // a holder that moves or does not evade
    Spot,     // every holder in range evades where it stands
    Nothing,  // flagged without a holder in range
};

inline uint64_t Mix(uint64_t digest, Held held, uint64_t holder)
{
    uint64_t const part = static_cast<uint64_t>(held) + (held == Held::Spot ? holder * 4 : 0);
    return (digest ^ part) * 1099511628211ull;
}

inline constexpr uint64_t kDigestSeed = 14695981039346656037ull;

// The leader is looked at this often; the ladder ticks faster.
inline constexpr uint32_t kSampleMs = 1000;

struct Watch
{
    uint32_t sampledMs = 0;  // 0 = never
    uint32_t gateSinceMs = 0;
    uint64_t digest = 0;
    Gate gate = Gate::Free;
    Gate before = Gate::Free;   // the gate before this one, and how long it held
    uint32_t beforeMs = 0;
};

inline bool SampleDue(Watch& watch, uint32_t now)
{
    if (watch.sampledMs && now - watch.sampledMs < kSampleMs)
        return false;
    watch.sampledMs = now ? now : 1;
    return true;
}

// True when a line is due.
inline bool Step(Watch& watch, uint32_t now, Gate gate, uint64_t digest)
{
    bool const first = watch.gateSinceMs == 0;
    bool const gateChanged = first || gate != watch.gate;
    if (gateChanged)
    {
        watch.before = watch.gate;
        watch.beforeMs = first ? 0 : now - watch.gateSinceMs;
        watch.gate = gate;
        watch.gateSinceMs = now ? now : 1;
    }
    bool const changed = gateChanged || digest != watch.digest;
    watch.digest = digest;
    return changed;
}
}  // namespace DcHoldTraceRules

#endif  // _PLAYERBOT_DCHOLDTRACERULES_H
