/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCROOMCLEARRULES_H
#define _PLAYERBOT_DCROOMCLEARRULES_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "DcClock.h"

// The game-free rules of a room-aggro boss's room pre-clear (dungeons WDL3): the leader clears the room pack by pack
// and gives up after DungeonClear.RoomClearTimeout seconds of ready time without progress, pulling the boss with what
// is left (DungeonClearRoomTrashValue); its lane refusals are measured again after a kill (DcTargeting).
//
// Progress is a KILL. It is counted over every unit the room-trash filter has kept since the boss became the next
// one (`Seen`), never by the filter's own count: the filter's exclusions (behind a door seen from where the tank
// stands, off its level, inside the boss's band) change as the tank walks, and a count that fell whenever the tank
// stepped round a corner re-armed the valve and dropped the refusals for ever (Deadmines, WDL3's matrix: 21 minutes
// at one room without a pull). A tick on which the filter keeps nothing while seen units live is such a move too:
// the caller passes it as outside the room, which pauses the clock. Pinned by tests/dc-room-clear-rules-selftest.cpp.
namespace DcRoomClearRules
{
// Every unit the filter has kept for the current boss, by raw guid. Reset with the boss.
struct Seen
{
    std::vector<uint64_t> units;
    std::vector<uint8_t> dead;  // per unit, as of the last Refresh
    uint32_t kills = 0;         // deaths among them since the boss became next; only grows (a respawn killed
                                // again counts again)
};

// Adds the units the filter keeps this tick (alive ones) to the seen set.
inline void Note(Seen& seen, std::vector<uint64_t> const& kept)
{
    for (uint64_t const guid : kept)
        if (std::find(seen.units.begin(), seen.units.end(), guid) == seen.units.end())
        {
            seen.units.push_back(guid);
            seen.dead.push_back(0);
        }
}

// Reads each seen unit's life, counts each new death (or despawn) as a kill, and returns how many still live:
// the count falls only on a kill, whatever the filter keeps this tick.
template <typename IsAlive>
inline uint32_t Refresh(Seen& seen, IsAlive&& isAlive)
{
    uint32_t alive = 0;
    for (std::size_t i = 0; i < seen.units.size(); ++i)
    {
        if (isAlive(seen.units[i]))
        {
            ++alive;
            seen.dead[i] = 0;
        }
        else if (!seen.dead[i])
        {
            seen.dead[i] = 1;
            ++seen.kills;
        }
    }
    return alive;
}

// --- the no-progress valve (RoomClearTimeout) ------------------------------------------------------------------
struct RoomClearClock
{
    uint32_t lastRemaining = 0;  // live count at the last progress (0 = none yet)
    uint32_t idleMs = 0;         // observed ready time since that progress
    uint32_t lastTickMs = 0;     // when the clock last ran (0 = never)
};

// The longest gap between two evaluations that still counts as observed. The value polls every 500ms while it
// is read; a longer gap means nobody read it (the at-boss gate stops reaching it while the party rests or loots,
// the tank walked out of the room) and time nobody watched must not be charged as "stalled".
inline constexpr uint32_t DC_ROOM_CLEAR_MAX_OBSERVED_GAP_MS = 2000;

// One tick of the valve. `remaining` is the room's live count (Refresh over Seen; 0 = every seen unit dead, the
// room is clear). True once `timeoutMs` of READY time has passed with it never dropping.
//
// Only time the party could have been pulling counts. A `busy` tick (in combat, resting, looting, not yet set),
// a tick outside the room (`inRoom` false) and an unobserved gap pause the clock: a room whose packs each need a
// fight plus a full-mana rest does not read as stalled between them, the walk in is not charged, and a tank whose
// detours keep leaving the room window cannot hold the clock at zero (pausing, not re-arming). A respawn churn
// that never lowers the count still adds up its ready gaps and gives up. Progress (a smaller count, or the first
// sighting) re-arms it.
inline bool RoomClearGiveUpDue(RoomClearClock& c, uint32_t remaining, bool inRoom, bool busy, uint32_t now,
                               uint32_t timeoutMs)
{
    uint32_t const prevTick = c.lastTickMs;
    c.lastTickMs = now ? now : 1;

    if (remaining == 0)
    {
        c.lastRemaining = 0;
        c.idleMs = 0;
        return false;
    }
    if (c.lastRemaining == 0 || remaining < c.lastRemaining)
    {
        c.lastRemaining = remaining;
        c.idleMs = 0;
        return false;
    }
    // A unit first seen later (a patroller walking in) raises the count. Track the new high so that killing it
    // reads as progress, but leave the idle time alone.
    if (remaining > c.lastRemaining)
        c.lastRemaining = remaining;
    if (!inRoom)
        return false;

    // Guards the unsigned subtraction against a tick stamped ahead of `now`; holds across the clock's wrap.
    uint32_t const elapsed = (prevTick && DcStampReached(prevTick, now)) ? now - prevTick : 0;
    if (!busy && elapsed <= DC_ROOM_CLEAR_MAX_OBSERVED_GAP_MS)
        c.idleMs += elapsed;

    return timeoutMs && c.idleMs > timeoutMs;
}

// Lane refusals were measured against the room as it stood; a kill since then (Seen::kills moved from its value
// when the list was written; it is reset with the boss, so a new boss's room drops them too) can open any of
// them, so the list is dropped and every pack measured again. A unit first seen later is no kill.
inline bool ShouldDropLaneRefusals(uint32_t killsNow, uint32_t killsAtWrite) { return killsNow != killsAtWrite; }

// --- the at-boss gate: an examined room (dungeons WD24) --------------------------------------------------------
// The room-trash filter runs only once the tank has EXAMINED the room; before that its set is empty, and an empty
// set read as "clear" opened the at-boss gate. Scholomance (WD22): the tank stood at the boss's engage range in
// sight of it while the forced path probe still said "not reached" (TankReachedRoomByPath), so the boss pull came
// before the room clear and woke the whole room.
//
// The room counts as examined once the tank reached it by path or stands at the boss's engage range (where the
// boss pull would start, so the filter runs before it can). It stays examined while the tank works inside the
// room window (out at a pack the path probe may say "not reached" again), and is examined afresh after the tank
// left the window (the walk back after a wipe). `latch` is per boss, reset with it.
inline bool RoomExamined(bool& latch, bool reachedByPath, bool atBossEngage, bool inRoomWindow)
{
    if (reachedByPath || atBossEngage)
        latch = true;
    else if (!inRoomWindow)
        latch = false;
    return latch;
}

// Whether the pull of the next boss may start. A room-aggro boss's pull waits until its room is examined and
// cleared, or given up on (the RoomClearTimeout valve). Every wait ends: at the engage range the room reads
// examined, so an unexamined hold lasts at most one refresh of the value, and the valve ends a hold on trash.
inline bool BossPullMayStart(bool roomAggroBoss, bool examined, std::size_t trashRemaining, bool gaveUp)
{
    if (!roomAggroBoss || gaveUp)
        return true;
    return examined && trashRemaining == 0;
}
}  // namespace DcRoomClearRules

#endif
