/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCASSISTPICKRULES_H
#define _PLAYERBOT_DCASSISTPICKRULES_H

// Which enemy of the party's fight a follower without a target takes first (class combat KE2c), game-free so a selftest
// proves it (tests/dc-assist-pick-rules-selftest.cpp)
namespace DcAssistPickRules
{
    // One enemy as the follower stands to it
    struct Place
    {
        bool seen = false;   // in its line of sight
        float yards = 0.0f;  // in the plane
        bool held = false;   // by a control that damage breaks, or banished
    };

    // Whether left is taken before right. A held enemy comes last: the follower's attack would end the control. An
    // enemy in sight comes before one out of it, and of two in sight the kill order every damage dealer uses decides:
    // before() asks it. One out of sight the follower has to walk to: the nearer one, the shorter way into the fight,
    // where the kill order then chooses among what it sees
    template <class Before>
    bool Sooner(Place const& left, Place const& right, Before const& before)
    {
        if (left.held != right.held)
            return right.held;
        if (left.seen != right.seen)
            return left.seen;
        return left.seen ? before() : left.yards < right.yards;
    }
}

#endif
