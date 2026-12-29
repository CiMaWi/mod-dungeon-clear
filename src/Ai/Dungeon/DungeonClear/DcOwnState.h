/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCOWNSTATE_H
#define _PLAYERBOT_DCOWNSTATE_H

#include <memory>

#include "ObjectGuid.h"

#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"

struct DcExitWalk;  // Util/DcExitWalk.h

// A bot's own part of a dungeon-clear run: its way back, its way out, its own clocks and walking positions. The
// run's state (DcRunState) is the party's. Read through DcRun::Own; cleared with the run (DisableDungeonClear).
struct DcOwnState
{
    // The run's owner left the instance and the run ended with it (DcWipe::AskAway), on a member that is not the
    // owner.
    bool ownerLeft = false;

    // This bot's own clock of its look at the creatures nobody can reach (Util/DcNoFight.h).
    uint32 noFightTickMs = 0;

    // === leaving the instance (every member bot, dungeons WD3a) ===================
    // Set on each member bot of an all-bot party by DungeonClearDisableOnClearedAction
    // AFTER the run's Reset, so the run's end hands its members a way out; read by
    // the `dungeon clear leave instance` trigger (non-null = leaving) and its
    // action, and by DcStrategyGate's strip, which writes the `leave` row once the
    // member stands outside. Held by pointer so this header stays light; Reset() and
    // `dc on` clear it, and it is bound to the instance id it was set in.
    std::shared_ptr<DcExitWalk> exit;

    // === a wipe (dungeons WD3b, Util/DcWipeRules.h) ================================
    // `wipe`: this member's way back after its party died, on its own state (a ghost walks on another map's thread
    // than the run's owner). Set by the first body that sees the wipe (DcWipe::NoteBody), read by the "find corpse"
    // override (the walk to the entrance), the `dungeon clear wipe recovery` rung (risen inside) and DcStrategyGate's
    // strip, which keeps the run of a member in recovery. Cleared with the run's own Reset() (`dc on`/`dc off`, the
    // run's end); the end of a run at its second wipe sets the members' `wipe` again after that reset.
    DcWipeRecovery wipe;
    // `away` (dungeons WD19): the run's owner away on its own way back (a death short of a wipe), on this member's own
    // state: stamped by the owner's body on the members on its map before it releases (or by a member risen alone
    // with no owner inside), cleared by the owner when it rises inside; a member alive inside past its bound leaves.
    DcAwayOwner away;

    // THE PER-FOLLOWER ADVANCE LATCH (DcHorEscape::DecideFollow). Set when this
    // bot is further from the party's stand point than STAND_LEAVE_LEASH,
    // cleared when it gets inside STAND_LEASH — the same Schmitt pair the driver
    // uses on the tank, and for the same reason: without the hysteresis the rung
    // hands the tick back to MoveChase halfway through a 136yd leg and the bot
    // is walked back onto the add it left.
    bool   horFollowAdvancing = false;

    // --- Blackrock Depths: the Iron Hall's safe-spot hop (map 230) -------------
    //
    // The hop in flight (DungeonClearIronHallSafeSpot): where this bot is going
    // and when it set off (0 = none). While it is set the rung keeps the tick and
    // the follow-tank clamp holds, so neither MoveChase nor the follow can turn
    // the bot round halfway and park it back in the fire.
    float  ironHallHopX = 0.0f;
    float  ironHallHopY = 0.0f;
    uint32 ironHallHopMs = 0;
    // When this bot was first seen standing still in the fire (0 = it is not).
    uint32 ironHallStillMs = 0;

    // --- Blackrock Depths: the Lyceum close-up (map 230) ----------------------
    //
    // When this bot started walking back inside DcLyceumCloseUp::CLOSE_TO of its
    // tank (0 = it is not closing up). The latch is the hysteresis: begun past
    // LEASH, the walk runs until CLOSE_TO, not until the bot crosses LEASH again.
    uint32 lyceumCloseUpMs = 0;

    // --- The Oculus: this member's drake (map 578, on EVERY member) ------------
    ObjectGuid ocBaseGuid;             // the drake PrepareBase last set up
    uint32 ocMountIssuedMs = 0;        // the Call cast went out (the settle clock)
    uint32 ocMasterWaitSinceMs = 0;    // a master holding its own mount for its members, since
    uint32 ocEssenceWaitSinceMs = 0;   // on Drakos's ring without an essence, since (GIVER_WAIT_MS)
    uint32 ocLegSeq = 0;               // the plan leg this member's cursor belongs to
    uint8  ocLegDest = 0xFF;
    uint8  ocLegPhase = 0;
    bool   ocLegPadCentre = false;     // re-planned onto lane 0 after PAD_FALLBACK_MS
    uint8  ocLegCount = 0;
    uint8  ocLegCursor = 0;
    float  ocLegWp[18]{};              // up to six waypoints, x y z
    uint32 ocLegArrivedMs = 0;
    uint32 ocProgressMs = 0;           // when the drake last moved LEG_PROGRESS_YD
    float  ocProgressX = 0.0f, ocProgressY = 0.0f, ocProgressZ = 0.0f;
    bool   ocStallReissued = false;
    uint8  ocRiderAction = 0;          // DcOculusRider::Action last logged

    // Drop this member's drake leg: a new leg, a dismount, or a mount on a
    // different drake all start from where the drake is, never from a stale cursor.
    void ClearOcLeg()
    {
        ocLegSeq = 0;
        ocLegDest = 0xFF;
        ocLegPhase = 0;
        ocLegPadCentre = false;
        ocLegCount = 0;
        ocLegCursor = 0;
        ocLegArrivedMs = 0;
        ocProgressMs = 0;
        ocStallReissued = false;
    }
};

#endif  // _PLAYERBOT_DCOWNSTATE_H
