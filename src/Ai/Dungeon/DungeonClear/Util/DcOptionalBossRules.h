/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCOPTIONALBOSSRULES_H
#define _PLAYERBOT_DCOPTIONALBOSSRULES_H

#include <algorithm>
#include <cstdint>

// The game-free half of an optional boss (DungeonBossInfo::optional, water-movement WM17b): the party tries it once.
// The first attempt that fails puts it on the run's skip set, and the run goes on to the next boss; it never ends the
// run. The writers are DcActionShared::GiveUpOptionalBoss and its callers; pinned by t/TestBlackfathomDeeps.cpp.
namespace DcOptionalBossRules
{
    // How the attempt failed
    enum class Lost : uint8_t
    {
        None,
        Wipe,   // the whole party died on its way to the boss or at it
        Air,    // the leader began its second way up for air with the boss alive
        NoWay,  // no way leads there, or none on (the run would end `stuck_way`)
        Rez,    // a body that nobody could raise in time (the run would end `rez_timeout`)
    };

    // The `gave_up` row's whole src
    inline char const* RowWord(Lost lost)
    {
        switch (lost)
        {
            case Lost::Wipe:
                return "gave_up wipe";
            case Lost::Air:
                return "gave_up air";
            case Lost::NoWay:
                return "gave_up no_way";
            case Lost::Rez:
                return "gave_up rez";
            default:
                return nullptr;
        }
    }

    // A fight that takes a second way up for air does not come to its end under water
    inline constexpr uint32_t kRises = 2;

    // The run's attempt, on its owner; no entry: the target is no optional boss
    struct Attempt
    {
        uint32_t entry = 0;
        uint32_t rises = 0;
        bool rising = false;  // the leader goes up for air or fills its breath there
    };

    // The target picker's answer: `entry` is the optional boss it aims at now, 0 any other target. A boss that died
    // is no target any more, so its attempt is over
    inline void Aim(Attempt& attempt, uint32_t entry)
    {
        if (attempt.entry == entry)
            return;
        // A rise that goes on already does not belong to the new target
        attempt = Attempt{entry, 0, attempt.rising};
    }

    // The leader as the picker sees it. The second rise ends the attempt
    inline Lost OnLook(Attempt& attempt, bool rising)
    {
        bool const begins = rising && !attempt.rising;
        attempt.rising = rising;
        if (!attempt.entry || !begins)
            return Lost::None;
        return ++attempt.rises >= kRises ? Lost::Air : Lost::None;
    }

    // The seconds a fight with a boss is expected to last: the bot's own seconds for a usual creature, for a creature
    // of `health` times the usual health that `dealers` members share
    inline float FightSeconds(float ownSeconds, float health, uint32_t dealers)
    {
        return ownSeconds * std::max(health, 1.0f) / static_cast<float>(std::max(dealers, 1u));
    }
}  // namespace DcOptionalBossRules

#endif  // _PLAYERBOT_DCOPTIONALBOSSRULES_H
