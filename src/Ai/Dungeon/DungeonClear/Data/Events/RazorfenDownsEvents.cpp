/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonEventTables.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonRosterBuilders.h"

#include "GameObject.h"
#include "InstanceScript.h"
#include "Player.h"
#include "Playerbots.h"
#include "SharedDefines.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTargeting.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTickMemo.h"

#include <unordered_set>

// --- Razorfen Downs (map 129) — the GONG, CONDITIONAL + REPEATABLE --------
// The first thing a party does in RFD: ring the gong (GO 148917) by the
// entrance to summon Tuten'kash. The encounter is staged — each ring summons a
// wave (Tomb Fiends, then Tomb Reavers) and after the THIRD ring Tuten'kash
// himself spawns. The gong's SmartAI disables it (GO_FLAG_NOT_SELECTABLE) the
// instant it is rung and re-enables it only once the wave's deaths tick its
// kill-counter — so the server decides when the next wave (or the boss) can be
// summoned. A re-armed gong does not mean the party has recovered, so each ring
// also waits for the ordinary between-pulls readiness check.
//
// Navigation is done by Tuten'kash's BOSS anchor, which sits ON the gong
// (BossRosterRegistry): the tank travels to the gong exactly as it would to any
// boss — the long-range pathfinder, the dynamic-pull camps and the combat
// handling all drive it, which a bespoke event move cannot (an event-driven
// long haul fights the pull camp and never resets it — the live failure that
// sank the earlier LongMoveTo). The event therefore needs NO long travel of its
// own: once the tank is at the gong it clears the room, then rings.
//
// Condition 4 gates the event on the tank being AT the gong (within range), the
// gong being selectable, Tuten'kash absent and not skipped, and the party being
// ready for a pull — so it fires only once boss-nav has delivered the tank,
// preempting the boss-not-present stall (relevance 31 > 20). The anchor and the
// ring target are the SAME point (the gong), so there is no tug-of-war between
// boss-nav and the event.
//
// REPEATABLE so it re-fires for each of the three rings instead of latching
// after the first; the gong's own selectable flag (condition 4) paces the rings
// and Tuten'kash being summoned ends the loop (the 3rd ring leaves the gong
// NOT_SELECTABLE, so condition 4 reads false). Rendered first in the panel
// (PanelBeforeBoss 7355) since it precedes boss #0.
//
// --- "Approach Tuten'kash" (condition 11) — go to him and fight him --------
// The ring phase parks the tank AT the gong. Tuten'kash is summoned ~83yd off
// (creature_summon_groups: 2487.94, 804.22) and his SmartAI walks him, once, to
// a spot ~37yd from the gong, OUTSIDE his aggro radius. After a fight he let go
// of he walks back to where he was summoned and stays there. So he can stand in
// either place or on the way, and nowhere does he come to the party.
//
// The event therefore leads to the living creature: its one step seeks him by
// entry and the engage pipeline walks the tank to wherever he is and opens the
// fight. It is due while he is up within the scan range of the tank; farther
// off, his boss anchor brings the party back to the gong, from where both of
// his places are in range. REPEATABLE, so it leads there again after a fight he
// was lost in. His encounter bit (killed) ends it. Folded under Tuten'kash in
// the panel (he gates it).

namespace
{
    bool RfdGong(Player* bot, AiObjectContext* context);
    bool RfdApproach(Player* bot, AiObjectContext* context);

    constexpr float RFD_GONG_X = 2552.44f, RFD_GONG_Y = 856.984f, RFD_GONG_Z = 51.495f;

    // How far "Approach Tuten'kash" looks for him, its condition and its step
    // alike: he is summoned ~83yd from the gong (where the tank rings) and goes
    // back there after a fight he let go of.
    constexpr float RFD_TUTENKASH_SCAN = 100.0f;
}

void RegisterRazorfenDownsEvents(std::vector<DungeonEvent>& out)
{
    out.push_back(EventBuilder(129, 1, "Ring the Gong")
                      .Conditional(&RfdGong)
                      .Repeatable()
                      .PanelBeforeBoss(/*Tuten'kash*/ 7355)
                      // Dynamic pulls stand down here while the summon event is
                      // pending. Clear nearby trash before it can join a wave.
                      // Condition 4 only holds within its ring range of the gong,
                      // so the outer part of this radius is cleared by pulling
                      // from there, not by walking out to it. The lower-hall
                      // packs are beyond the radius and are left alone.
                      .ClearRadius(RFD_GONG_X, RFD_GONG_Y, RFD_GONG_Z, /*radius*/ 50.0f)
                      // searchRadius must cover condition 4's ring range (30yd)
                      // so a tank parked at the far edge still finds the gong and
                      // HopTos the last yards to Use() it.
                      .UseGO(/*gong*/ 148917, /*searchRadius*/ 35.0f)
                      .Build());

    out.push_back(EventBuilder(129, 2, "Approach Tuten'kash")
                      .Conditional(&RfdApproach)
                      .Repeatable()
                      .PanelBeforeBoss(/*Tuten'kash*/ 7355)
                      .KillCreatureEngage(/*Tuten'kash*/ 7355, /*count*/ 1, RFD_TUTENKASH_SCAN)
                      .Build());
}

// --- The gong activation condition (condition 4, repeatable) --------------
// The gong (GO 148917) summons Tuten'kash in three rings, a wave of trash
// between each. The gong's SmartAI flips it NOT_SELECTABLE the instant it is
// rung and re-enables it only once that wave's deaths tick its kill-counter, so
// it paces itself. This condition is the gate for the REPEATABLE "Ring the Gong"
// event: DUE while the party should ring again.
//
// Travel to the gong is NOT the event's job — Tuten'kash's boss anchor sits on
// the gong, so the boss navigation (pathfinder + dynamic-pull camps + combat)
// delivers the tank there exactly as to any boss. This gate therefore also
// requires the tank to already be AT the gong: that way the event fires only
// after boss-nav has arrived (preempting the boss-not-present stall to ring),
// and never hijacks the long approach with an event-driven move.
namespace
{
    constexpr uint32 RFD_GONG = 148917;
    constexpr uint32 RFD_TUTENKASH = 7355;
    // Tuten'kash is DungeonEncounter bit 0 (the map's first encounter), so his
    // kill flips bit 0 of the completed-encounter mask — the authoritative "the
    // gong event is finished" signal even after his corpse despawns.
    constexpr uint32 RFD_TUTENKASH_BIT = 0;
    // How close the tank must be to the gong for the ring to fire. Comfortably
    // larger than the boss engage range so the event takes over the instant
    // boss-nav has parked the tank at the gong, before the stall escalates.
    constexpr float RFD_GONG_RING_RANGE = 30.0f;

    bool RfdGong(Player* bot, AiObjectContext* context)
    {
        // Done for good once Tuten'kash is up (the 3rd ring summoned him — let
        // the boss flow take him) or already killed (his encounter bit is set).
        if (DcTargeting::FindLiveCreatureOnMap(bot, RFD_TUTENKASH))
            return false;
        InstanceScript* inst = DcTargeting::GetInstanceScript(bot);
        if (inst && (inst->GetCompletedEncounterMask() & (1u << RFD_TUTENKASH_BIT)))
            return false;
        // `dc skip` retires this event only while it is due. Issued while the
        // party is still recovering, it skips Tuten'kash instead; don't summon
        // waves for a skipped boss once the party is ready again.
        if (context->GetValue<std::unordered_set<uint32>&>(DcKey::Skipped)->Get().count(RFD_TUTENKASH))
            return false;

        // The gong must exist, be selectable (the previous wave is dead and its
        // SmartAI re-armed it) and shut. A NOT_SELECTABLE / already-activated
        // gong means a wave is still up — let combat finish before the next ring.
        GameObject* gong = bot->FindNearestGameObject(RFD_GONG, 200.0f);
        if (!gong)
            return false;
        if (gong->HasGameObjectFlag(GO_FLAG_NOT_SELECTABLE) ||
            gong->GetGoState() != GO_STATE_READY)
            return false;

        // Only ring once boss-nav has parked the tank at the gong — otherwise the
        // event would preempt the boss travel partway and try to drive it itself.
        if (!bot->IsWithinDist(gong, RFD_GONG_RING_RANGE))
            return false;

        // A selectable gong can summon the next wave before the party has recovered.
        return DcTickMemoAccess::BetweenPullsReady(bot, context, /*requireNoLoot*/ true);
    }

    // --- the approach gate (condition 11, repeatable) ---------------------
    // DUE while Tuten'kash has been summoned (the 3rd ring is rung), lives within
    // the scan range of the tank and is not yet killed: the party goes to him.
    // Reads false before he is up (the gong event still owns the ring phase) and
    // once his encounter bit is set (dead) — the two gates (gong selectable vs
    // boss present) are mutually exclusive, so the gong and approach events never
    // both fire.
    bool RfdApproach(Player* bot, AiObjectContext* /*context*/)
    {
        // Done for good once he is killed — his kill flips encounter bit 0, the
        // signal that survives even after his corpse despawns.
        InstanceScript* inst = DcTargeting::GetInstanceScript(bot);
        if (inst && (inst->GetCompletedEncounterMask() & (1u << RFD_TUTENKASH_BIT)))
            return false;

        // Only once the 3rd ring has SUMMONED him, and with the range of the
        // step's own search: a creature the step does not see would complete it.
        return bot->FindNearestCreature(RFD_TUTENKASH, RFD_TUTENKASH_SCAN,
                                        /*alive*/ true) != nullptr;
    }
}

// --- roster patch (relocated from BossRosterRegistry) --------------------
void RegisterRazorfenDownsRoster(std::vector<BossRosterPatch>& t)
{
    using namespace DcRoster;

    // --- Razorfen Downs (map 129) --------------------------------
    // Tuten'kash is the first encounter (DungeonEncounter bit 0) but he has
    // NO static creature spawn — he is summoned only after the party rings
    // the entrance gong three times (see the "Ring the Gong" conditional
    // event + condition 4). With no spawn, BossSpawnIndex never emits him,
    // so without this he would never head the list, be travelled to, or be
    // tracked. Add him with his real encounterIndex 0 (default) so his kill
    // flips bit 0 the moment he spawns.
    //
    // The anchor sits ON THE GONG (148917 @ 2552,857), NOT his summon spot.
    // This is deliberate: it makes the boss navigation drive the tank to
    // the gong exactly as to any boss — long-range pathfinder, dynamic-pull
    // camps, combat — which is the robust travel an event step cannot do.
    // The gong event then clears the room and rings. While he is absent the tank
    // arrives at the gong and the event (relevance 31) rings, preempting the
    // boss-not-present stall (relevance 20); once the third ring summons him
    // at his real spot (~80yd off) live-boss tracking retargets the engage
    // to his actual position.
    {
        BossRosterPatch p;
        p.mapId = 129;
        p.add = {
            MakeBoss(7355, 129, "Tuten'kash",
                     /*on the gong*/ RFD_GONG_X, RFD_GONG_Y, RFD_GONG_Z, /*completionFrom*/ 0),
        };
        t.push_back(std::move(p));
    }
}
