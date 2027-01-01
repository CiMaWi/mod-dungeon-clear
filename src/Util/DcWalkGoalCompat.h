/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWALKGOALCOMPAT_H
#define _PLAYERBOT_DCWALKGOALCOMPAT_H

#include <vector>

#include "ObjectGuid.h"
#include "PlayerbotAI.h"

// The movement layer of the CiMaWi fork (Steering) takes the creature a walk goes to fight by name, so the walk does
// not go round it, wait for it or hold the bot off at its aggro reach. Upstream-shaped playerbots have no Steering,
// and the call is then nothing.
#if __has_include("Ai/Steering/Steering.h")
#include "Ai/Steering/Steering.h"
#include "Ai/Steering/SteeringStore.h"
#define DC_HAS_WALK_GOAL 1
#endif

namespace DcWalkGoal
{
    // Renewed on every tick the leader walks at the boss; the stamp lapses by itself (about 2 s), so nothing clears it
    inline void Note(PlayerbotAI* botAI, ObjectGuid goal)
    {
#ifdef DC_HAS_WALK_GOAL
        Steering::NoteWalkGoal(botAI, goal);
#else
        (void)botAI;
        (void)goal;
#endif
    }

    // The layer refuses a bare MovePoint of the bot's AI: true is a move that failed (positioning §7)
    inline bool Refused(PlayerbotAI* botAI, char const* name)
    {
#ifdef DC_HAS_WALK_GOAL
        return botAI && Steering::Refuses(botAI, Steering::Raw::Move, name);
#else
        (void)botAI;
        (void)name;
        return false;
#endif
    }

    // A creature beside that one, named until it is dead or gone: one that blocked the walk (DcWayPull)
    inline void NoteBeside(PlayerbotAI* botAI, ObjectGuid unit)
    {
#ifdef DC_HAS_WALK_GOAL
        Steering::NoteWalkBeside(botAI, unit);
#else
        (void)botAI;
        (void)unit;
#endif
    }

    // Right after a walk's accepted order, where the caller will ask WalkBlocked for it: the order's launch, 0 without
    // one
    inline uint32 Hear(PlayerbotAI* botAI)
    {
#ifdef DC_HAS_WALK_GOAL
        return Steering::HearsBlocked(botAI);
#else
        (void)botAI;
        return 0;
#endif
    }

    // Whether the movement layer held the walk of this launch before creatures it found no way round (`by`, empty where
    // it names none): true once per hold, which then ends
    inline bool WalkBlocked(PlayerbotAI* botAI, uint32 launch, std::vector<ObjectGuid>& by)
    {
#ifdef DC_HAS_WALK_GOAL
        std::vector<BlockedWay::Spot> shut;
        if (!Steering::WalkBlocked(botAI, launch, 0, &shut))
            return false;
        for (BlockedWay::Spot const& spot : shut)
            by.push_back(ObjectGuid(spot.id));
        return true;
#else
        (void)botAI;
        (void)launch;
        (void)by;
        return false;
#endif
    }

    // Whether the movement layer leads the bot round creatures, or holds it before them, for a walk: it refuses every
    // order meanwhile
    inline bool Leads(PlayerbotAI* botAI)
    {
#ifdef DC_HAS_WALK_GOAL
        return Steering::Walks(botAI) && !Steering::Pulls(botAI);
#else
        (void)botAI;
        return false;
#endif
    }

    // The creature the layer's last answer to a walk was about: it goes round it or gave the walk up at it. Empty: none
    inline ObjectGuid Before(PlayerbotAI* botAI)
    {
#ifdef DC_HAS_WALK_GOAL
        return botAI->steering ? ObjectGuid(botAI->steering->walkCreature) : ObjectGuid::Empty;
#else
        (void)botAI;
        return ObjectGuid::Empty;
#endif
    }

    // The bot's AI looks again this soon: out of combat it looks every 1.5 to 4.5 s by itself. Said anew in each look
    inline void LookIn(PlayerbotAI* botAI, uint32 ms)
    {
#ifdef DC_HAS_WALK_GOAL
        botAI->LookAgainIn(ms);
#else
        (void)botAI;
        (void)ms;
#endif
    }

    // After a walk's order was given: it ends at that place
    inline void NoteEnd(PlayerbotAI* botAI, Position const& end)
    {
#ifdef DC_HAS_WALK_GOAL
        Steering::NoteWalkEnd(botAI, end.GetPositionX(), end.GetPositionY(), end.GetPositionX(), end.GetPositionY(),
                              end.GetPositionZ(), end);
#else
        (void)botAI;
        (void)end;
#endif
    }

    // The caller gives up the walk the layer leads: the bot is its own again, and the next order is taken
    inline void Drop(PlayerbotAI* botAI)
    {
#ifdef DC_HAS_WALK_GOAL
        if (!Leads(botAI))
            return;
        // Its own place is the end of no walk under way, also where the next goal stands beside the old one
        Steering::WalkGoesTo(botAI, botAI->GetBot()->GetPosition());
        // A glide along the route is no noted walk
        if (Leads(botAI))
            Steering::Clear(botAI, Steering::Source::Walk);
#else
        (void)botAI;
#endif
    }
}

#endif
