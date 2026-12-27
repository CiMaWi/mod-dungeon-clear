/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWAYPULLRULES_H
#define _PLAYERBOT_DCWAYPULLRULES_H

#include <cstddef>
#include <cstdint>
#include <vector>

// A CREATURE IN THE DRIVER'S WAY IS THE DRIVER'S NEXT PULL (pathing-instances PI1). The movement layer holds the leader
// up to 3 s before a creature it finds no way round, for the walk's owner to take that answer. The driver never took
// it and ordered the same walk again, so one leader stood 710 such holds in a row before a companion of its next boss.
// Now each creature that blocked is kept here and named to the movement layer until it is gone, so it holds the driver
// once at most; what the driver does with it is Decide's.
//
// Game-free: the glue (Util/DcWayPull.cpp) reads the creature; pinned by tests/dc-way-pull-rules-selftest.cpp.
namespace DcWayPullRules
{
    // The creature as the glue reads it when the walk is blocked
    struct Blocker
    {
        bool alive = false;            // false: dead, despawned or off the map meanwhile
        uint32_t bossEntry = 0;        // the run's boss it is, or whose summon it is; 0: neither
        bool bossOpen = false;         // that boss is still to be killed: not passed over, no objective
        bool bossSummon = false;       // the summon of a living boss, on the run's list or not
        float toNextBossYd = -1.0f;    // to the living next boss; negative: he is not on the map
        bool attackable = false;       // a possible target the run may pull
    };

    // The run as it stands
    struct Run
    {
        uint32_t nextEntry = 0;        // the next boss (an objective's entry matches no creature)
        bool nextPulledBack = false;   // the next boss is fought at a camp and never walked to (BossPullbackRegistry)
        bool choiceTaken = false;      // a boss chosen before this one, or a running event, says what comes next
        float togetherYd = 0.0f;       // creatures this near each other fight together: the engine's assistance radius
    };

    enum class Act : uint8_t
    {
        None,            // gone meanwhile: nothing to fight, the way is clear
        FightWithNext,   // the next boss, or what stands with him: his own path pulls it
        LeaveToPullBack, // the same where he is pulled back: neither kept nor named, so no walk goes into his reach
        NextBoss,        // another boss: he becomes the next one
        Pull,            // the next pull
        WalkOn,          // no pull of its own: the driver walks on, and a fight it opens is fought
    };

    inline Act Decide(Blocker const& b, Run const& run)
    {
        if (!b.alive)
            return Act::None;
        if ((b.bossEntry && b.bossEntry == run.nextEntry) ||
            (b.toNextBossYd >= 0.0f && b.toNextBossYd <= run.togetherYd))
            return run.nextPulledBack ? Act::LeaveToPullBack : Act::FightWithNext;
        if (b.bossEntry)
            return b.bossOpen && !run.choiceTaken ? Act::NextBoss : Act::WalkOn;
        return b.attackable && !b.bossSummon ? Act::Pull : Act::WalkOn;
    }

    // One creature that blocked the driver, kept until it is gone. pull: the pull target scans return it first
    struct Held
    {
        uint64_t guid = 0;
        bool pull = false;
    };

    // The movement layer takes this many names at once (Steering's WALK_BESIDE_MAX); past it the oldest goes
    inline constexpr std::size_t kHeldMax = 8;

    inline void Keep(std::vector<Held>& held, uint64_t guid, bool pull)
    {
        for (Held& h : held)
        {
            if (h.guid != guid)
                continue;
            h.pull = pull;
            return;
        }
        if (held.size() >= kHeldMax)
            held.erase(held.begin());
        held.push_back({guid, pull});
    }

    // The pulled creature's pack as the camp has to answer it (dungeons-4 WJ21): whichever member is pulled, the others
    // come along, and each that shoots has to lose sight of the camp.
    struct PackMember
    {
        bool bound = false;       // the pulled creature itself, or spawned in a formation or a linked pair with it
        float dist2dYd = 0.0f;    // to the pulled creature
        float dzYd = 0.0f;        // height between them
        bool ranged = false;      // it fights from afar
    };

    // The indices of the members that come along and shoot; none: the camp needs no cover
    inline std::vector<std::size_t> Shooters(std::vector<PackMember> const& members, float radiusYd, float floorYd)
    {
        std::vector<std::size_t> shooters;
        for (std::size_t i = 0; i < members.size(); ++i)
        {
            PackMember const& m = members[i];
            float const height = m.dzYd < 0.0f ? -m.dzYd : m.dzYd;
            if (m.ranged && (m.bound || (m.dist2dYd <= radiusYd && height <= floorYd)))
                shooters.push_back(i);
        }
        return shooters;
    }
}  // namespace DcWayPullRules

#endif
