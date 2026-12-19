/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of a room pre-clear's progress rules (src/Ai/Dungeon/DungeonClear/Util/DcRoomClearRules.h,
// dungeons WDL3): progress is a kill of a unit the room-trash filter has kept, not the filter's own count, so a
// filter whose exclusions move as the tank walks neither re-arms the no-progress valve nor drops the lane
// refusals; the valve pauses outside the room, on a tick the filter keeps nothing, while busy and over unobserved
// gaps, and gives up after its ready time. Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>`
// (tests/selftests.json).
#include <cstdint>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcRoomClearRules.h"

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

using namespace DcRoomClearRules;

constexpr uint32_t kTimeout = 30000;

// A room of 15 units, guids 1..15; `dead` holds the killed ones.
struct Room
{
    std::set<uint64_t> dead;
    Seen seen;
    bool keptAny = false;  // the filter kept something this tick: the value passes `inRoom` false otherwise

    // One poll: the filter keeps `kept` this tick (alive ones only); returns the valve's live count.
    uint32_t Poll(std::vector<uint64_t> const& kept)
    {
        std::vector<uint64_t> alive;
        for (uint64_t const g : kept)
            if (!dead.count(g))
                alive.push_back(g);
        keptAny = !alive.empty();
        Note(seen, alive);
        return Refresh(seen, [this](uint64_t g) { return dead.count(g) == 0; });
    }
};

std::vector<uint64_t> Range(uint64_t from, uint64_t to)
{
    std::vector<uint64_t> v;
    for (uint64_t g = from; g <= to; ++g)
        v.push_back(g);
    return v;
}

// The filter's view as the tank walks round the boss's sphere: the kept set shrinks and grows tick by tick
// (WDL3's leader log: kept 15, 14, 2, 9, 4, ...), nothing dies.
std::vector<uint64_t> Flicker(uint32_t tick)
{
    switch (tick % 4)
    {
        case 0:
            return Range(1, 15);
        case 1:
            return Range(1, 2);
        case 2:
            return Range(1, 9);
        default:
            return Range(3, 6);
    }
}

void FlickerIsNoProgress()
{
    Room room;
    RoomClearClock byKills;
    RoomClearClock byFilter;  // the old measure: the filter's own count
    bool killsDue = false;
    bool filterDue = false;
    uint32_t dueAt = 0;
    for (uint32_t tick = 0, now = 1000; tick < 200; ++tick, now += 500)
    {
        std::vector<uint64_t> const kept = Flicker(tick);
        uint32_t const live = room.Poll(kept);
        bool const due = RoomClearGiveUpDue(byKills, live, true, false, now, kTimeout);
        if (due && !killsDue)
            dueAt = now;
        killsDue = killsDue || due;
        filterDue =
            filterDue || RoomClearGiveUpDue(byFilter, static_cast<uint32_t>(kept.size()), true, false, now, kTimeout);
    }
    Check(killsDue, "a filter that flickers with nothing killed gives up on the room");
    Check(dueAt > 1000 + kTimeout && dueAt <= 1000 + kTimeout + 1000,
          "it gives up right after the timeout of ready time (at " + std::to_string(dueAt) + ")");
    Check(!filterDue, "the filter's own count would have re-armed the valve for ever (the WDL3 stall)");
    Check(room.seen.units.size() == 15, "every unit the filter kept is seen once");
}

void KillIsProgress()
{
    Room room;
    RoomClearClock c;
    uint32_t now = 1000;
    for (; now < 26000; now += 500)
        RoomClearGiveUpDue(c, room.Poll(Flicker(now / 500)), true, false, now, kTimeout);
    room.dead.insert(7);
    bool due = RoomClearGiveUpDue(c, room.Poll(Range(1, 15)), true, false, now, kTimeout);
    Check(!due && c.idleMs == 0 && c.lastRemaining == 14, "a kill re-arms the valve");
    for (now += 500; now < 26000 + kTimeout; now += 500)
        due = due || RoomClearGiveUpDue(c, room.Poll(Range(1, 15)), true, false, now, kTimeout);
    Check(!due, "a kill buys a whole timeout of ready time");
    // A unit that leaves the filter alive is no kill.
    due = RoomClearGiveUpDue(c, room.Poll(Range(1, 3)), true, false, now, kTimeout);
    Check(c.lastRemaining == 14, "a unit leaving the filter alive is no progress");
}

void KeptNothingPauses()
{
    Room room;
    RoomClearClock c;
    uint32_t now = 1000;
    for (; now <= 21000; now += 500)
        RoomClearGiveUpDue(c, room.Poll(Range(1, 15)), true, false, now, kTimeout);
    uint32_t const idle = c.idleMs;
    uint32_t const live = room.Poll({});
    bool due = RoomClearGiveUpDue(c, live, room.keptAny, false, now, kTimeout);
    Check(!due && live == 15 && c.lastRemaining == 15 && c.idleMs == idle,
          "a tick on which the filter keeps nothing, nothing dead, pauses the clock (no re-arm)");
    for (now += 500; now <= 40000 && !due; now += 500)
        due = RoomClearGiveUpDue(c, room.Poll(Range(1, 15)), room.keptAny, false, now, kTimeout);
    Check(due, "and the valve still gives up after 30 s of ready time in all");
    for (uint64_t g = 1; g <= 15; ++g)
        room.dead.insert(g);
    RoomClearClock e;
    RoomClearGiveUpDue(e, 15, true, false, 1000, kTimeout);
    Check(room.Poll({}) == 0, "every seen unit dead: the live count is 0");
    RoomClearGiveUpDue(e, 0, room.keptAny, false, 1500, kTimeout);
    Check(e.lastRemaining == 0 && e.idleMs == 0, "and the cleared room resets the clock");
}

void OutsideTheRoomPauses()
{
    RoomClearClock c;
    uint32_t now = 1000;
    bool due = false;
    for (; now <= 21000; now += 500)
        due = due || RoomClearGiveUpDue(c, 10, true, false, now, kTimeout);
    uint32_t const idle = c.idleMs;
    for (; now <= 41000; now += 500)
        due = due || RoomClearGiveUpDue(c, 10, false, false, now, kTimeout);
    Check(!due && c.idleMs == idle && idle == 20000, "outside the room the clock pauses, keeping its 20 s");
    for (; now <= 52000 && !due; now += 500)
        due = RoomClearGiveUpDue(c, 10, true, false, now, kTimeout);
    Check(due && c.idleMs > kTimeout && c.idleMs <= kTimeout + 500,
          "back in the room it goes on and gives up after 30 s in all");
}

void PausesAndResets()
{
    RoomClearClock c;
    bool due = false;
    uint32_t now = 1000;
    for (; now <= 101000; now += 500)
        due = due || RoomClearGiveUpDue(c, 6, true, true, now, kTimeout);
    Check(!due && c.idleMs == 0, "busy time (a fight, a rest, loot) is not charged");
    RoomClearGiveUpDue(c, 6, true, false, now, kTimeout);
    RoomClearGiveUpDue(c, 6, true, false, now + 60000, kTimeout);
    Check(c.idleMs == 500, "an unobserved gap is not charged");
    RoomClearGiveUpDue(c, 0, true, false, now + 60500, kTimeout);
    Check(c.lastRemaining == 0 && c.idleMs == 0, "an empty room resets the clock");
    RoomClearClock z;
    due = false;
    for (now = 1000; now <= 300000; now += 500)
        due = due || RoomClearGiveUpDue(z, 6, true, false, now, 0);
    Check(!due, "timeout 0 never gives up");
    RoomClearClock p;
    RoomClearGiveUpDue(p, 5, true, false, 1000, kTimeout);
    RoomClearGiveUpDue(p, 6, true, false, 1500, kTimeout);
    Check(p.lastRemaining == 6 && p.idleMs == 500, "a unit first seen later raises the high, idle kept");
    RoomClearGiveUpDue(p, 5, true, false, 2000, kTimeout);
    Check(p.idleMs == 0, "killing it is progress");
}

void LaneRefusalsDropOnAKill()
{
    Room room;
    room.Poll(Range(1, 15));
    room.Poll(Range(1, 9));
    uint32_t const atWrite = room.seen.kills;
    Check(atWrite == 0, "the refusals are written against the room's kills");
    room.Poll(Range(1, 2));
    Check(!ShouldDropLaneRefusals(room.seen.kills, atWrite), "the filter shrinking drops no refusal");
    room.Poll(Range(1, 15));
    Check(!ShouldDropLaneRefusals(room.seen.kills, atWrite), "nor its growing back");
    room.dead.insert(3);
    room.Poll(Range(1, 15));
    Check(ShouldDropLaneRefusals(room.seen.kills, atWrite), "a kill drops them");

    // A unit first seen after the list was written, then a kill: the live count is back where it was at the write
    // (16 - 1 = 15), the kill count moved, so the kill still drops the list.
    uint32_t const liveAtWrite = room.Poll(Range(1, 15));
    uint32_t const killsAtWrite = room.seen.kills;
    room.Poll(Range(1, 16));
    room.dead.insert(4);
    uint32_t const liveNow = room.Poll(Range(1, 16));
    Check(liveNow == liveAtWrite, "a sighting then a kill leaves the live count unchanged");
    Check(ShouldDropLaneRefusals(room.seen.kills, killsAtWrite), "yet the kill drops the refusals");

    // A respawn is no kill; killing it again is one.
    uint32_t const kills = room.seen.kills;
    room.dead.erase(4);
    room.Poll(Range(1, 16));
    Check(room.seen.kills == kills, "a respawn is no kill");
    room.dead.insert(4);
    room.Poll(Range(1, 16));
    Check(room.seen.kills == kills + 1, "killing it again is one");
    Check(ShouldDropLaneRefusals(0, kills), "a new boss (kills reset) drops the old list");
}

// WD24: an empty room-trash set read before the room was examined is no "clear". The failing shape (Scholomance,
// WD22): the tank stood at the boss's engage range in sight of it while the forced path probe said "not reached",
// so the filter never ran, the empty set opened the at-boss gate and the boss pull woke the room.
void UnexaminedRoomHoldsThePull()
{
    bool latch = false;
    bool const examined = RoomExamined(latch, /*reachedByPath*/ false, /*atBossEngage*/ true, /*inRoomWindow*/ true);
    Check(examined, "at the boss's engage range the room counts as examined whatever the path probe says");
    Check(!BossPullMayStart(true, /*examined*/ false, 0, /*gaveUp*/ false),
          "an unexamined room holds the pull of a room boss although its set is empty");
    Check(!BossPullMayStart(true, true, 12, false), "an examined room with trash left holds the pull");
    Check(BossPullMayStart(true, true, 0, false), "an examined clear room lets the pull start");
    Check(BossPullMayStart(true, false, 12, true), "a room given up on lets the pull start");
    Check(BossPullMayStart(false, false, 0, false), "a boss without a room is not held");
    Check(BossPullMayStart(false, false, 7, false), "nor by trash it has no room for");

    bool byPath = false;
    Check(RoomExamined(byPath, true, false, true), "a tank that reached the room by path examined it");
}

// Once examined, the room stays examined while the tank works inside the room window (out at a pack the path
// probe may again say "not reached": the clear must not drop and hand the tank back to the boss approach), and
// is examined afresh after the tank left the window (a run back after a wipe).
void ExaminedLatchesInsideTheWindow()
{
    bool latch = false;
    Check(!RoomExamined(latch, false, false, false), "far on the approach the room is unexamined");
    Check(!RoomExamined(latch, false, false, true), "inside the window but neither reached nor at the boss: not yet");
    Check(RoomExamined(latch, false, true, true), "at the boss: examined");
    Check(RoomExamined(latch, false, false, true), "out at a pack inside the window: still examined");
    Check(!RoomExamined(latch, false, false, false), "out of the window: unexamined again");
    Check(!RoomExamined(latch, false, false, true), "and back inside it, not before reaching the room or the boss");
}

// Generated sweep: every combination of the inputs.
//  - The pull of a room boss never starts while the room is unexamined or trash remains, unless given up.
//  - Every wait ends: wherever the at-boss gate can be reached (the tank at the boss's engage range) the room
//    reads examined, so an unexamined hold never outlasts one value refresh; the valve ends a hold on trash.
void Sweep()
{
    int bad = 0;
    for (int roomBoss = 0; roomBoss < 2; ++roomBoss)
        for (int examined = 0; examined < 2; ++examined)
            for (std::size_t trash : {std::size_t(0), std::size_t(1), std::size_t(5)})
                for (int gaveUp = 0; gaveUp < 2; ++gaveUp)
                {
                    bool const may = BossPullMayStart(roomBoss, examined, trash, gaveUp);
                    bool const expect = !roomBoss || gaveUp || (examined && trash == 0);
                    if (may != expect)
                        ++bad;
                }
    Check(bad == 0, "sweep: a room boss is pulled only examined and clear, or given up (" + std::to_string(bad) +
                        " wrong of 24)");

    int open = 0;
    for (int latch0 = 0; latch0 < 2; ++latch0)
        for (int path = 0; path < 2; ++path)
            for (int window = 0; window < 2; ++window)
            {
                bool latch = latch0;
                if (!RoomExamined(latch, path, /*atBossEngage*/ true, window))
                    ++open;
            }
    Check(open == 0,
          "sweep: at the boss's engage range the room always reads examined (" + std::to_string(open) + " not of 8)");
}
}  // namespace

int main()
{
    FlickerIsNoProgress();
    KillIsProgress();
    KeptNothingPauses();
    OutsideTheRoomPauses();
    PausesAndResets();
    LaneRefusalsDropOnAKill();
    UnexaminedRoomHoldsThePull();
    ExaminedLatchesInsideTheWindow();
    Sweep();
    std::cout << "dc-room-clear-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
