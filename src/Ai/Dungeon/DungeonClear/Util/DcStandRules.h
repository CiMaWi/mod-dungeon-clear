/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSTANDRULES_H
#define _PLAYERBOT_DCSTANDRULES_H

#include <algorithm>
#include <cstdint>

// The clock of a party of bots that stands (dungeons WJ22, WJ24): hold to the bound, look again once, then end. Pure.
namespace DcStandRules
{
enum class Stand : uint8_t
{
    None,
    Door,  // the run is paused at a shut door
    Way,   // no way to the next boss
};

enum class Verdict : uint8_t
{
    Hold,
    LookAgain,
    End,
};

inline constexpr uint32_t kDoorBoundMs = 60000;
inline constexpr uint32_t kWayBoundMs = 120000;
// A rest of the way counts as a new lowest only by this much: the same route measured twice differs by less.
inline constexpr float kWayGainYd = 5.0f;
// The most one look adds to the clock: a gap between looks (the leader fighting or dead) does not count.
inline constexpr uint32_t kStepMs = 5000;

// In memory only.
struct State
{
    Stand kind = Stand::None;
    uint64_t subject = 0;  // the door's GUID; a way: the next boss's entry
    uint32_t boss = 0;     // the next boss: another one is another stand
    uint32_t heldMs = 0;
    uint32_t lastMs = 0;
    bool looked = false;  // the fresh look has been used
};

struct Sight
{
    Stand kind = Stand::None;
    uint64_t subject = 0;
    uint32_t boss = 0;
    uint32_t nowMs = 0;
    bool fighting = false;  // anyone in the party
    bool botsOnly = false;  // with a person the clock never runs
};

// One look at a stand. LookAgain and End stay due until the caller acts (Looked, or the run's end).
inline Verdict Observe(State& state, Sight const& sight, uint32_t boundMs)
{
    if (state.kind != sight.kind || state.subject != sight.subject || state.boss != sight.boss)
        state = State{sight.kind, sight.subject, sight.boss, 0, sight.nowMs, false};
    uint32_t const step = std::min(sight.nowMs - state.lastMs, kStepMs);
    state.lastMs = sight.nowMs;
    if (!sight.botsOnly)
        return Verdict::Hold;
    if (!sight.fighting)
        state.heldMs += step;
    if (state.heldMs < boundMs)
        return Verdict::Hold;
    return state.looked ? Verdict::End : Verdict::LookAgain;
}

// The fresh look was taken: the clock starts over, and the next bound ends the run.
inline void Looked(State& state)
{
    state.looked = true;
    state.heldMs = 0;
}

// No way to the next boss (dungeons WJ24): measured by the rest of the way along the route, not by the stall message.
struct Way
{
    State stand;  // Stand::None until a stall starts the clock
    uint32_t target = 0;  // the next boss's entry
    float lowest = 1.0e9f;  // the lowest rest of a complete way to it, yards
    uint32_t lookMs = 0;  // the caller's throttle
};

// Another target is another way.
inline void Aim(Way& way, uint32_t target)
{
    if (way.target == target)
        return;
    way = Way{};
    way.target = target;
}

// A stall for want of a way: starts the clock, never restarts it.
inline void Stall(Way& way, uint32_t target, uint32_t nowMs)
{
    Aim(way, target);
    if (way.stand.kind == Stand::None)
        way.stand = State{Stand::Way, target, target, 0, nowMs, false};
}

// The rest of a complete way, measured whether the clock runs or not. A new lowest starts it over.
inline void NoteRest(Way& way, uint32_t target, float rest)
{
    Aim(way, target);
    if (rest + kWayGainYd > way.lowest)
        return;
    way.lowest = rest;
    way.stand.heldMs = 0;
}

// `holding`: the party rests, loots or is at an event.
inline Verdict ObserveWay(Way& way, uint32_t target, uint32_t nowMs, bool fighting, bool holding, bool botsOnly)
{
    Aim(way, target);
    if (way.stand.kind == Stand::None)
        return Verdict::Hold;
    return Observe(way.stand, {Stand::Way, target, target, nowMs, fighting || holding, botsOnly}, kWayBoundMs);
}
}  // namespace DcStandRules

#endif  // _PLAYERBOT_DCSTANDRULES_H
