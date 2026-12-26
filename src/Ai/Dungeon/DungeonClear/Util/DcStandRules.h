/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSTANDRULES_H
#define _PLAYERBOT_DCSTANDRULES_H

#include <algorithm>
#include <cstdint>

// The clock of a party of bots that stands (dungeons WJ22): hold until the bound, look again once, then end. Pure.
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
}  // namespace DcStandRules

#endif  // _PLAYERBOT_DCSTANDRULES_H
