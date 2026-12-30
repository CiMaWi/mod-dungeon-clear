/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCBOSSWALKRULES_H
#define _PLAYERBOT_DCBOSSWALKRULES_H

#include <cstdint>

// THE BOSS STAGE GIVES THE WALK BACK (dungeons-5 DN3). Near the boss the engage rung takes the walk from the long
// route and walks straight at him. With that walk refused and no sight for a strike from afar (a wall between) nothing
// was left to do, while the route's own driver stood still "at the boss": 2.8 h in one run. The stage owns the walk
// only while it can walk or strike; else the party is not "at the boss" and the long route leads on to his own place.
//
// The walk stays given back until the stage can do something with it: a strike from afar, or a boss within the
// walk-in's end. Not until the refusal ages: nobody asks for the direct walk meanwhile, so the two would take turns.
//
// Game-free: pinned by tests/dc-boss-walk-rules-selftest.cpp.
namespace DcBossWalkRules
{
    struct State
    {
        uint64_t boss = 0;  // the boss whose walk is given back; 0: none
    };

    // The boss as the leader stands to him now
    struct Sight
    {
        uint64_t boss = 0;
        bool strikes = false;  // in sight and near enough to be tagged from afar
        bool beside = false;   // no walk is left: within the walk-in's end
    };

    // `refusedSinceMs` 0: not refused
    inline bool GivesBack(bool walkRefused, bool moving, bool strikes, uint32_t refusedSinceMs, uint32_t nowMs,
                          uint32_t graceMs)
    {
        if (!walkRefused || moving || strikes || refusedSinceMs == 0)
            return false;
        // Unsigned difference: a wrap of the clock still measures the true time
        return nowMs - refusedSinceMs >= graceMs;
    }

    inline bool IsGivenBack(State const& state, uint64_t boss) { return state.boss != 0 && state.boss == boss; }

    // One look: whether the stage owns the walk to this boss. Another boss is another walk.
    inline bool Owns(State& state, Sight const& sight)
    {
        if (IsGivenBack(state, sight.boss) && !sight.strikes && !sight.beside)
            return false;
        state = State{};
        return true;
    }
}

#endif  // _PLAYERBOT_DCBOSSWALKRULES_H
