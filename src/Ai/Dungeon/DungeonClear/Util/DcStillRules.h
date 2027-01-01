/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSTILLRULES_H
#define _PLAYERBOT_DCSTILLRULES_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Since when has a run not moved on (dungeons DN20)? One clock for every stand, on the run's record, and only
// progress writes it: no look at a gate, no new leader, no pause, no fight. Pure.
//
// Signs: the encounter mask grew, more anchors are cleared, the tank came nearer to a boss than ever, a creature was
// killed that the run had not killed, an event reached a step it had not reached, a member walked into a cell no member
// had been in. A teleport, a rise and a repeated step are none.
namespace DcStillRules
{
inline constexpr uint32_t kBoundMs = 20 * 60 * 1000;
inline constexpr uint32_t kTestBoundMs = 60 * 1000;  // a test party's (constraint shortgiveup)
inline constexpr uint32_t kLookMs = 1000;  // the party is looked at no more often than this
inline constexpr float kCellYd = 20.f;
inline constexpr float kGainYd = 1.f;  // nearer than ever counts from this much
// A member that is further from where it was than it can have walked was teleported
inline constexpr float kJumpYd = 30.f;
inline constexpr float kJumpYdPerSec = 20.f;
inline constexpr uint32_t kJumpMaxMs = 3000;
// Summoned creatures have no spawn id: they count by kind and event stage, up to this many, so endless adds run out
inline constexpr uint32_t kSummonedPerStage = 40;

struct Pos
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
};

struct Member
{
    uint64_t guid = 0;
    Pos pos;
};

// What one look at the party sees. The members: the living ones inside the run's instance
struct Facts
{
    uint32_t mask = 0;       // completed encounters
    uint32_t anchors = 0;    // cleared anchors
    uint32_t bossEntry = 0;  // the next boss on this map, 0: none
    float bossDist = 0.f;    // the leader's to it
    uint64_t leader = 0;
    std::vector<Member> members;
};

// The run's record holds one. In memory only: a restored run starts anew
struct State
{
    uint32_t stampMs = 0;  // getMSTime() of the last sign of progress (0: unarmed)
    uint32_t lookMs = 0;   // of the last look (0: none yet)
    uint32_t told = 0;     // bounds a person has been told of since the last sign
    uint32_t mask = 0;
    uint32_t anchors = 0;
    uint64_t stage = 0;                           // the event step running now
    std::unordered_map<uint32_t, float> nearest;  // by boss entry
    std::unordered_map<uint64_t, Pos> seen;       // each member's last place
    std::unordered_set<uint64_t> cells;
    std::unordered_set<uint32_t> killed;              // spawn ids
    std::unordered_map<uint64_t, uint32_t> summoned;  // by entry and stage
    std::unordered_set<uint64_t> steps;               // by event and step
};

inline void Sign(State& state, uint32_t nowMs)
{
    state.stampMs = nowMs ? nowMs : 1;
    state.told = 0;
}

inline uint64_t StageKey(uint32_t eventId, uint32_t step) { return (static_cast<uint64_t>(eventId) << 32) | step; }

inline uint64_t CellKey(Pos const& pos)
{
    auto const part = [](float v)
    { return static_cast<uint64_t>(static_cast<int64_t>(std::floor(v / kCellYd)) + 0x8000) & 0xFFFF; };
    return (part(pos.x) << 32) | (part(pos.y) << 16) | part(pos.z);
}

inline bool Due(State const& state, uint32_t nowMs) { return !state.lookMs || nowMs - state.lookMs >= kLookMs; }

// One look. The first one only notes what is there
inline void Look(State& state, Facts const& facts, uint32_t nowMs)
{
    bool const first = !state.lookMs;
    float const reach =
        kJumpYd + kJumpYdPerSec * static_cast<float>(std::min(nowMs - state.lookMs, kJumpMaxMs)) / 1000.f;
    state.lookMs = nowMs ? nowMs : 1;
    if (!state.stampMs)
        Sign(state, nowMs);

    bool progressed = (facts.mask & ~state.mask) != 0 || facts.anchors > state.anchors;
    state.mask |= facts.mask;
    state.anchors = std::max(state.anchors, facts.anchors);

    bool leaderJumped = false;
    for (Member const& member : facts.members)
    {
        auto const [it, fresh] = state.seen.try_emplace(member.guid, member.pos);
        float const dx = member.pos.x - it->second.x;
        float const dy = member.pos.y - it->second.y;
        float const dz = member.pos.z - it->second.z;
        bool const jumped = !fresh && std::sqrt(dx * dx + dy * dy + dz * dz) > reach;
        it->second = member.pos;
        if (member.guid == facts.leader)
            leaderJumped = jumped;
        if (state.cells.insert(CellKey(member.pos)).second && !fresh && !jumped)
            progressed = true;
    }

    // Per boss: two targets that take turns do not start each other's distance anew
    if (facts.bossEntry)
    {
        auto const [it, fresh] = state.nearest.try_emplace(facts.bossEntry, facts.bossDist);
        if (!fresh && facts.bossDist < it->second - kGainYd)
        {
            it->second = facts.bossDist;
            progressed = progressed || !leaderJumped;
        }
    }

    if (progressed && !first)
        Sign(state, nowMs);
}

// A member killed a creature. spawnId 0: summoned
inline void Killed(State& state, uint32_t spawnId, uint32_t entry, uint32_t nowMs)
{
    if (spawnId)
    {
        if (state.killed.insert(spawnId).second)
            Sign(state, nowMs);
        return;
    }
    // entry above, then the stage's event and step
    uint64_t const key = (static_cast<uint64_t>(entry) << 32) ^ ((state.stage >> 32) << 8) ^ (state.stage & 0xFF);
    uint32_t& count = state.summoned[key];
    if (count < kSummonedPerStage)
    {
        ++count;
        Sign(state, nowMs);
    }
}

// The event step that runs now
inline void Stage(State& state, uint32_t eventId, uint32_t step) { state.stage = StageKey(eventId, step); }

// An event went on to `step`: a sign the first time only
inline void Reached(State& state, uint32_t eventId, uint32_t step, uint32_t nowMs)
{
    if (state.steps.insert(StageKey(eventId, step)).second)
        Sign(state, nowMs);
}

enum class Verdict : uint8_t
{
    Go,
    Tell,  // a person is in the party: say it, once per bound
    End,   // end the run as failed
    Done,  // end the run as done: every boss is, only the way out is missing
};

struct Sight
{
    uint32_t nowMs = 0;
    bool person = false;
    bool nothingLeft = false;
    uint32_t boundMs = kBoundMs;
};

// Is an answer other than Go due? What a tick may ask without looking at the party
inline bool Over(State const& state, uint32_t nowMs, uint32_t boundMs)
{
    return state.stampMs && (nowMs - state.stampMs) / boundMs > state.told;
}

// End and Done stay due until the caller acts
inline Verdict Ask(State& state, Sight const& sight)
{
    if (!state.stampMs)
        Sign(state, sight.nowMs);
    uint32_t const bounds = (sight.nowMs - state.stampMs) / sight.boundMs;
    if (!bounds)
        return Verdict::Go;
    if (sight.nothingLeft)
        return Verdict::Done;
    if (!sight.person)
        return Verdict::End;
    if (bounds <= state.told)
        return Verdict::Go;
    state.told = bounds;
    return Verdict::Tell;
}
}  // namespace DcStillRules

#endif  // _PLAYERBOT_DCSTILLRULES_H
