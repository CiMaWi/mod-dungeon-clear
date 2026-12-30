/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCEXITRULES_H
#define _PLAYERBOT_DCEXITRULES_H

#include <cstdint>

// The game-free half of leaving the instance after a finished run (dungeons WD3a; the finder's way, WD6c): which
// way a member leaves by, how long its walk out may take, what a walk past that time does and which
// `DungeonRun leave <way>` word the member writes once it stands outside. DungeonClearLeaveInstanceAction gathers the
// facts (the stone, the route, the clock); the choices are made here, pinned by tests/dc-exit-rules-selftest.cpp.
namespace DcExitRules
{
    enum class Way : uint8_t
    {
        None,    // not decided yet (the member has not had its first leave tick)
        Walk,    // walk to the instance's exit and step into its trigger
        Hearth,  // use the hearthstone
        Finder,  // the dungeon finder's teleport out, back to where the member joined it (WD6c)
    };

    // The finder's port is a far teleport at the world thread's next session update; a member still inside after
    // this long counts the try as failed (the core refuses a dead, falling or fighting member, or another map).
    inline constexpr uint32_t kFinderWaitMs = 10000;
    inline constexpr uint32_t kMaxFinderTries = 2;

    // The finder's way out comes first for a member the finder brought in (its group is a dungeon finder group), as
    // the entrance it used may be one no walk reaches; once its tries are spent, the walk or the stone (Choose).
    inline bool TakesFinder(bool finderGroup, uint32_t finderTries)
    {
        return finderGroup && finderTries < kMaxFinderTries;
    }

    // A member in a fight gets no turn to leave (dungeons DN20): the ways out need it out of combat. When nobody has
    // struck it or its party for this long the fight only holds it, and it lets go. A fight that comes back without a blow is let
    // go at once.
    inline constexpr uint32_t kHeldMs = 5000;

    struct Held
    {
        uint32_t sinceMs = 0;  // since when nobody has struck it, 0: not in a fight
        uint32_t health = 0;
        bool letGo = false;  // it let a fight go, and nobody has struck it since
    };

    // One look of a leaving member. inReach: an attacker of its party stands in reach of its victim or casts
    inline bool LetsGo(Held& held, bool inFight, bool inReach, uint32_t health, uint32_t nowMs)
    {
        bool const struck = inFight && (inReach || (held.sinceMs && health < held.health));
        held.health = health;
        if (!inFight)
        {
            held.sinceMs = 0;
            return false;
        }
        if (struck || !held.sinceMs)
            held.sinceMs = nowMs ? nowMs : 1;
        if (struck)
            held.letGo = false;
        return !struck && (held.letGo || nowMs - held.sinceMs >= kHeldMs);
    }

    // A walk longer than this takes the stone when it is ready, as a player would rather hearth than walk back
    // through a whole cleared dungeon. 300 yd is about 45 s of running, several minutes on a winding route.
    inline constexpr float kLongWalkYd = 300.0f;

    // The walk's deadline: a base for the start and doors, plus three times the route at a 7 yd/s run.
    inline constexpr uint32_t kWalkBaseMs = 120000;
    inline constexpr uint32_t kWalkMsPerYd = 3u * 1000u / 7u;

    // A cast is given this long to take the bot out (the cast is 10 s, the transfer a moment more); a member still
    // inside after it counts the try as failed.
    inline constexpr uint32_t kHearthWaitMs = 20000;
    inline constexpr uint32_t kMaxHearthTries = 2;

    // A stone the use path refuses as busy (a cast, a queued spell, the global cooldown, a timed use until its row)
    // is pressed again once the member is free, as a player would: the wait spends no try (dungeons WDL7: a refusal
    // at the run's end spent both tries on two updates in a row). Busy past this long counts as a refused try, so a
    // member that never comes free still reaches the walk.
    inline constexpr uint32_t kHearthBusyWaitMs = 10000;

    inline bool WaitsForStone(bool busy, uint32_t busyForMs)
    {
        return busy && busyForMs < kHearthBusyWaitMs;
    }

    // Route builds a member may make: the first at its leave, one more after the walk lost its route.
    inline constexpr uint32_t kMaxRouteBuilds = 2;

    // A route lost while the member fought spends no build (dungeons WD20-i, a walk out after a wipe through creatures
    // that engage: both builds were lost to fights on the way, the member then stepped straight for the trigger and
    // stood short of it until its deadline). The fight moved it off the line; the route is still good to rebuild.
    inline bool SpendsRouteBuild(bool foughtSinceBuild)
    {
        return !foughtSinceBuild;
    }

    // The way, decided once at the member's first leave tick. stoneReady: the stone is owned, off cooldown and not
    // withheld by a test constraint. routeComplete: the route reaches the exit trigger.
    inline Way Choose(bool stoneReady, bool routeComplete, float walkYd)
    {
        if (stoneReady && (!routeComplete || walkYd > kLongWalkYd))
            return Way::Hearth;
        return Way::Walk;
    }

    inline uint32_t WalkDeadlineMs(float walkYd)
    {
        if (walkYd < 0.0f)
            walkYd = 0.0f;
        if (walkYd > 5000.0f)
            walkYd = 5000.0f;
        return kWalkBaseMs + static_cast<uint32_t>(walkYd) * kWalkMsPerYd;
    }

    // What a member does next when its current way cannot take it out: a walk past its deadline or a hearth that
    // failed. GiveUp ends the leaving (the member stays inside; the night check counts it), never a teleport.
    enum class Next : uint8_t
    {
        Walk,
        Hearth,
        GiveUp,
    };

    inline Next OnWalkOverdue(bool stoneReady, uint32_t hearthTries)
    {
        return stoneReady && hearthTries < kMaxHearthTries ? Next::Hearth : Next::GiveUp;
    }

    // walkOverdue: the hearth was the fallback of a walk already past its deadline, so walking again is no way out.
    inline Next OnHearthFailed(bool stoneReady, uint32_t hearthTries, bool haveRoute, bool walkOverdue)
    {
        if (stoneReady && hearthTries < kMaxHearthTries)
            return Next::Hearth;
        if (haveRoute && !walkOverdue)
            return Next::Walk;
        return Next::GiveUp;
    }

    // The leave row's word, nullptr for Way::None (no row: the member did not leave by a way of its own).
    inline char const* LeaveWord(Way way)
    {
        switch (way)
        {
            case Way::Walk:
                return "leave walk";
            case Way::Hearth:
                return "leave hearth";
            case Way::Finder:
                return "leave finder";
            default:
                return nullptr;
        }
    }
}

#endif
