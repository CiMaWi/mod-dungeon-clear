/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonEventTables.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonRosterBuilders.h"

#include <string>
#include <vector>

#include "GameObject.h"
#include "InstanceScript.h"
#include "Map.h"

// --- Blackfathom Deeps (map 48) ----------------------------------------------
//
// Seven encounters in DungeonEncounter order: Ghamoo-ra 4887 (bit 0), Lady
// Sarevess 4831 (1), Gelihast 6243 (2), Lorgus Jett 12902 (3), Old Serra'kis
// 4830 (5), Twilight Lord Kelris 4832 (6), Aku'mai 4829 (7) — bit 4 is unused
// on map 48 (DungeonEncounter.dbc). The order is kept natural (user decision,
// 2026-10-21): Kelris and Aku'mai last.
//
// OLD SERRA'KIS IS OPTIONAL (water-movement WM17b). He patrols the floor of the
// Forgotten Pool, 20-25yd under water in a cave with no air pocket. The party
// reaches him by the ordinary route: the server's search and the bots' own
// movement dive, and each bot goes up for air by itself. The first attempt that
// fails gives him up (DcOptionalBossRules) and the run goes on to Kelris.
//
// The navmesh (190 components; tools/bfd_islands in the research notes) makes
// Ghamoo-ra's lake -> Gelihast -> Lorgus -> Kelris -> Portal -> Aku'mai ONE
// connected walk (island #0). Everything else this file does is about the
// three places the mesh does not carry the party, in dungeon order:
//
//   1. THE JUMP PUZZLE (event 6). Detour's route from the entrance corridor
//      to Ghamoo-ra swims 88yd of the first pool to the SW corner — the
//      shortcut, which the user calls a BUG. Players swim along the south wall
//      to a dry pocket against the west wall, walk up its ramp out of the
//      water, and jump east across three rock islands (a ridge, a small
//      island, the big island) to the SW corner. Coordinates are the user's
//      live .gps capture (2026-10-21). The swim is ordinary navmesh: the
//      objective anchor IS the take-off, and Detour's only route there is the
//      water route up the ramp, so boss-nav swims the party in. The islands
//      are meshed but unlinked (#18 / #19 / #22), so the chain is four Jumps
//      with on-mesh walks between them, PARTY-WIDE: every bot jumps itself,
//      leader first, followers released one hop apart. A bot that misses a
//      jump is put back on the take-off and re-runs the chain (three falls ->
//      straight to the SW corner).
//
//   2. THE PASSAGE TO LADY SAREVESS (events 1 and 2). Her chamber (island #6)
//      is cut off from the lake by solid rock between x -390..-370; the only
//      link is a submerged passage under the chamber's south lip around
//      (-365..-345, 295..315), ~30yd long and ~10yd deep. The server's search
//      dives only where an end of the way is under water, so each leg goes to
//      the passage's floor first and on from there, both ways, party-wide;
//      stock boss-nav takes over on the far island (her 29-point patrol under
//      mod-individual-progression is an ordinary patrol).
//
//   3. THE FIRES OF AKU'MAI AND THE PORTAL (event 5). instance_blackfathom_deeps
//      opens the Portal of Aku'mai (21117) ONLY when all four fires (21118-
//      21121) read DONE and every wave summon they produced is dead. Each fire
//      is a plain button whose SmartAI summons a wave on Gossip Hello with no
//      once-only guard — a SECOND click summons a SECOND wave — so each click
//      is guarded on the script's own TYPE_FIREn == DONE (SkipIfInstanceData).
//      The portal is IsScriptOnly in DcEventDoorRegistry so boss-nav toward
//      Aku'mai never tries to open it (lock 85 would otherwise read as
//      clickable and auto-pause the run at a locked door).
//
//   4. THE FORGOTTEN POOL needs nothing here. Kelris is reached along a WALKWAY
//      (#0) over Serra'kis's pool. A bot that falls off lands on the pool floor
//      or its surface, neither linked to #0: the server's search leads out from
//      both, through the water and up the ramp at the pool's north end.
//
//   5. THE TEMPLE'S WALKWAY (event 9, before Serra'kis). The way to him runs
//      past the temple's west packs, and woken from the pool they are fought
//      from the water with no ground to stand on. An objective at the west end
//      makes boss-nav walk there first, on the dry walkway, so those packs are
//      met on it; its steps walk the walkway once more from its east end.
//      PERSISTENT: the first step lies far outside the anchor's radius. Not
//      party-wide: followers follow and fight as on any walk.
//
// Lorgus Jett needs nothing here: under mod-individual-progression he is a
// 1-of-3 spawn pool (guids 26173 / 695095 / 695096, all on the #0 corridor),
// and DungeonBossesValue re-anchors a pooled boss on the spawn the live
// creature stands at (DungeonBossInfo::spawns). Gelihast and his oracles stand
// in sub-yard water on the #0 sheet: plain boss-nav.
//
// Coordinates: every anchor and boss position is from the live acore_world DB;
// the jump puzzle is a live .gps capture; the passage's points were checked
// offline against the map's mesh and water boxes. A
// wrong jump coordinate shows up as a fall, which the chain handler logs,
// counts (`chainFalls`) and retries; it cannot wedge a run.

namespace
{
    // Instance script slots (blackfathom_deeps.h) and the encounter state value
    // the fire guard keys on. Authored from the header, not the DBC bit index.
    constexpr uint32 BFD_TYPE_FIRE1 = 1;
    constexpr uint32 BFD_TYPE_FIRE2 = 2;
    constexpr uint32 BFD_TYPE_FIRE3 = 3;
    constexpr uint32 BFD_TYPE_FIRE4 = 4;
    constexpr uint32 BFD_TYPE_AKU_MAI_EVENT = 5;  // the portal: DONE once the four fires' waves are dead
    constexpr uint32 BFD_STATE_DONE = 3;  // EncounterState::DONE

    constexpr uint32 BFD_GO_FIRE_1 = 21118;   // -> 4x Aku'mai Snapjaw 4825
    constexpr uint32 BFD_GO_FIRE_2 = 21119;   // -> 4x Murkshallow Softshell 4977
    constexpr uint32 BFD_GO_FIRE_3 = 21120;   // -> 4x Barbed Crustacean 4823
    constexpr uint32 BFD_GO_FIRE_4 = 21121;   // -> 2x Aku'mai Servant 4978
    constexpr uint32 BFD_GO_PORTAL = 21117;   // Portal of Aku'mai
    constexpr uint32 BFD_NPC_SNAPJAW = 4825;
    constexpr uint32 BFD_NPC_SOFTSHELL = 4977;
    constexpr uint32 BFD_NPC_CRUSTACEAN = 4823;
    constexpr uint32 BFD_NPC_SERVANT = 4978;
    constexpr uint32 BFD_NPC_SERRAKIS = 4830;

    // --- 1. the jump puzzle (user .gps capture, 2026-10-21) -----------------
    // The take-off at the top of the pocket's ramp, on mesh (#0): the objective
    // anchor and the chain's start / fall-retry point.
    constexpr float BFD_TAKEOFF_X = -360.27f, BFD_TAKEOFF_Y = 34.96f, BFD_TAKEOFF_Z = -53.09f;
    // Jump 4's landing at the SW corner, on mesh (#0): the chain's end / fall-
    // finalise point. From here Detour walks dry to the lake tunnel and fords
    // 43yd of knee-deep water to Ghamoo-ra's island.
    constexpr float BFD_LANDING_X = -314.77f, BFD_LANDING_Y = 68.71f, BFD_LANDING_Z = -53.57f;
    // The first pool's volume: anything below the -58.3 water line inside the
    // cavern (with a yard of slack) is "in the pool". Armed only from the first
    // jump (DcPartyWideChain::FallArmed) — the approach swims through it.
    constexpr float BFD_POOL_MIN_X = -366.0f, BFD_POOL_MAX_X = -265.0f;
    constexpr float BFD_POOL_MIN_Y = 0.0f, BFD_POOL_MAX_Y = 120.0f;
    constexpr float BFD_POOL_WATER_Z = -57.0f;

    // --- 2. the Sarevess passage --------------------------------------------
    G3D::Vector3 const BFD_PASSAGE_LAKE(-378.0f, 292.0f, -56.0f);     // the lake's surface, #0
    G3D::Vector3 const BFD_PASSAGE_FLOOR(-362.0f, 300.0f, -66.0f);    // under water in the middle, on the floor
    G3D::Vector3 const BFD_PASSAGE_CHAMBER(-348.0f, 320.0f, -55.5f);  // the chamber's surface, #6

    // --- 3. the fires -------------------------------------------------------
    constexpr float BFD_FIRES_X = -818.7f, BFD_FIRES_Y = -164.5f, BFD_FIRES_Z = -24.5f;
    constexpr float BFD_FIRE_SEARCH = 100.0f;

    // --- 4. the temple's walkway, its west end ------------------------------
    constexpr float BFD_WALKWAY_X = -820.0f, BFD_WALKWAY_Y = -79.0f, BFD_WALKWAY_Z = -29.6f;

}

void RegisterBlackfathomDeepsEvents(std::vector<DungeonEvent>& out)
{
    // --- 1. The jump puzzle (OBJ(0), key 0, before Ghamoo-ra) ---------------
    // Boss-nav swims the party to the take-off (the anchor); followers trail
    // the tank in and are held until released. The chain settles each bot on
    // the take-off, then jump / walk / jump across the three islands to the SW
    // corner. Walks are plain MoveTo: each island is its own meshed component,
    // so Detour paths along it. The roof is 10yd+ over every hop. PERSISTENT:
    // the chain is one-way (a bot on the big island cannot path back to the
    // pocket) and any combat gap would otherwise rewind it. Fall volume: the
    // pool below the -58.3 line, armed from jump 1.
    out.push_back(
        EventBuilder(48, 6, "Cross the jump puzzle")
            .Anchored(/*encounterIndex*/ 0)
            .Persistent()
            .PartyWide()
            .FallVolume(BFD_POOL_MIN_X, BFD_POOL_MAX_X, BFD_POOL_MIN_Y, BFD_POOL_MAX_Y, BFD_POOL_WATER_Z,
                        BFD_TAKEOFF_X, BFD_TAKEOFF_Y, BFD_TAKEOFF_Z,
                        BFD_LANDING_X, BFD_LANDING_Y, BFD_LANDING_Z, /*maxFalls*/ 3)
            // 0. up the pocket's ramp onto the take-off (a follower still in
            //    the water swims the last yards here)
            .MoveTo(BFD_TAKEOFF_X, BFD_TAKEOFF_Y, BFD_TAKEOFF_Z, /*radius*/ 1.5f)
            // 1. jump 1: pocket -> the ridge (#18), then walk it 19yd
            .Jump(-354.35f, 35.09f, -52.12f, /*radius*/ 1.5f)
            .MoveTo(-337.57f, 43.21f, -53.12f, /*radius*/ 1.5f)
            // 3. jump 2: ridge -> the small island (#19), then walk it 5yd
            .Jump(-334.89f, 48.72f, -53.12f, /*radius*/ 1.5f)
            .MoveTo(-330.01f, 50.59f, -53.12f, /*radius*/ 1.5f)
            // 5. jump 3: small island -> the big island (#22), then walk it 14yd
            .Jump(-323.65f, 50.43f, -53.12f, /*radius*/ 1.5f)
            .MoveTo(-315.25f, 61.75f, -53.12f, /*radius*/ 1.5f)
            // 7. jump 4: big island -> the SW corner, on mesh -> Done (the leader
            //    waits for the followers' chains here and nets any straggler)
            .Jump(BFD_LANDING_X, BFD_LANDING_Y, BFD_LANDING_Z, /*radius*/ 2.0f)
            .Build());

    // --- 2. The Sarevess passage, both ways (OBJ(1) key 1, OBJ(2) key 2) -----
    // The Wailing Caverns Serpentis pattern with a swim in place of the jump:
    // boss-nav delivers the tank to the lake's end like any boss, the event dives through,
    // stock boss-nav takes it the rest of the way on island #6 (trash +
    // Sarevess, patrol-aware). After the kill the second objective brings the
    // party back. PERSISTENT: a rewind would swim it back to the start.
    out.push_back(
        EventBuilder(48, 1, "Swim the passage to Lady Sarevess")
            .Anchored(/*encounterIndex*/ 1)
            .Persistent()
            .PartyWide()
            .MoveTo(BFD_PASSAGE_LAKE.x, BFD_PASSAGE_LAKE.y, BFD_PASSAGE_LAKE.z, /*radius*/ 3.0f)
            .MoveTo(BFD_PASSAGE_FLOOR.x, BFD_PASSAGE_FLOOR.y, BFD_PASSAGE_FLOOR.z, /*radius*/ 3.0f)
            .MoveTo(BFD_PASSAGE_CHAMBER.x, BFD_PASSAGE_CHAMBER.y, BFD_PASSAGE_CHAMBER.z, /*radius*/ 4.0f)
            .Build());

    out.push_back(
        EventBuilder(48, 2, "Swim back to the Pool of Ask'ar")
            .Anchored(/*encounterIndex*/ 2)
            .Persistent()
            .PartyWide()
            .MoveTo(BFD_PASSAGE_CHAMBER.x, BFD_PASSAGE_CHAMBER.y, BFD_PASSAGE_CHAMBER.z, /*radius*/ 3.0f)
            .MoveTo(BFD_PASSAGE_FLOOR.x, BFD_PASSAGE_FLOOR.y, BFD_PASSAGE_FLOOR.z, /*radius*/ 3.0f)
            .MoveTo(BFD_PASSAGE_LAKE.x, BFD_PASSAGE_LAKE.y, BFD_PASSAGE_LAKE.z, /*radius*/ 4.0f)
            .Build());

    // --- 4. Clear the temple's walkway (OBJ(4) key 5, before Serra'kis) ------
    out.push_back(
        EventBuilder(48, 9, "Clear the temple's walkway")
            .Anchored(/*encounterIndex*/ 5)
            .Persistent()
            .MoveTo(-741.0f, -56.0f, -32.0f, /*radius*/ 3.0f)
            .MoveTo(-769.0f, -59.0f, -30.0f, /*radius*/ 3.0f)
            .MoveTo(-797.0f, -61.0f, -30.0f, /*radius*/ 3.0f)
            .MoveTo(-809.0f, -62.0f, -30.0f, /*radius*/ 3.0f)
            .MoveTo(BFD_WALKWAY_X, BFD_WALKWAY_Y, BFD_WALKWAY_Z, /*radius*/ 3.0f)
            .Build());

    // --- 3. Light the Fires of Aku'mai (OBJ(3) key 7, before Aku'mai) --------
    // Light one fire, kill its wave, repeat; the script opens the portal on the
    // last wave's death. KillCreatureEngage rather than the passive gate: the
    // adds zone-aggro and run in, but one wedged at its spawn point 43yd away
    // would otherwise hang the gate; 90yd from the fires covers both spawn ends
    // (+-43yd) with margin. The script counts only summons: static snapjaws
    // beyond the portal and crustaceans on the lower floor share wave entries
    // but must neither hold a wave open nor become seek targets. NEVER re-click
    // a lit fire (a second wave): the click is skipped once the script's
    // TYPE_FIREn reads DONE, and the event is Persistent so a combat gap cannot
    // rewind to it. The wide GO search lets the tank walk back after a chase.
    // Kelris-first is by roster order (bit 6 before key 7); if a human skipped
    // him, lighting fire 21118 pulls him too (5.8yd) — acceptable. A worldserver restart mid-event
    // leaves the door shut forever (_requiredDeaths is not saved; core
    // limitation, not fixable module-side).
    out.push_back(
        EventBuilder(48, 5, "Light the Fires of Aku'mai")
            .Anchored(/*encounterIndex*/ 7)
            .Persistent()
            .ClearRadius(BFD_FIRES_X, BFD_FIRES_Y, BFD_FIRES_Z, /*radius*/ 40.0f)
            .UseGO(BFD_GO_FIRE_1, /*search*/ BFD_FIRE_SEARCH).SkipIfInstanceData(BFD_TYPE_FIRE1, BFD_STATE_DONE)
            .KillCreatureEngage(BFD_NPC_SNAPJAW, 1, /*search*/ 90.0f).SummonsOnly()
            .UseGO(BFD_GO_FIRE_2, /*search*/ BFD_FIRE_SEARCH).SkipIfInstanceData(BFD_TYPE_FIRE2, BFD_STATE_DONE)
            .KillCreatureEngage(BFD_NPC_SOFTSHELL, 1, /*search*/ 90.0f).SummonsOnly()
            .UseGO(BFD_GO_FIRE_3, /*search*/ BFD_FIRE_SEARCH).SkipIfInstanceData(BFD_TYPE_FIRE3, BFD_STATE_DONE)
            .KillCreatureEngage(BFD_NPC_CRUSTACEAN, 1, /*search*/ 90.0f).SummonsOnly()
            .UseGO(BFD_GO_FIRE_4, /*search*/ BFD_FIRE_SEARCH).SkipIfInstanceData(BFD_TYPE_FIRE4, BFD_STATE_DONE)
            .KillCreatureEngage(BFD_NPC_SERVANT, 1, /*search*/ 90.0f).SummonsOnly()
            .WaitForGOState(BFD_GO_PORTAL, GO_STATE_ACTIVE, /*timeout*/ 60000, /*search*/ 60.0f)
            .Build());

}

// --- roster patch ----------------------------------------------------------
// Five OBJECTIVES, each sharing its ordering key with the boss it
// precedes (the objective-before-boss tie-break runs it first); every kept
// boss keeps its DungeonEncounter bit and position. Old Serra'kis (bit 5) is
// optional — see the header. Final order:
//   0 jump puzzle -> Ghamoo-ra | 1 dive -> Sarevess | 2 swim back -> Gelihast |
//   3 Lorgus (live spawn) | 5 walkway -> Serra'kis | 6 Kelris | 7 fires -> Aku'mai.
void RegisterBlackfathomDeepsRoster(std::vector<BossRosterPatch>& t)
{
    using namespace DcRoster;

    BossRosterPatch p;
    p.mapId = 48;
    p.optional = { BFD_NPC_SERRAKIS };
    p.add = {
        MakeObjective(OBJ(0), /*encounterIndex*/ 0, 48, "Cross the jump puzzle",
                      BFD_TAKEOFF_X, BFD_TAKEOFF_Y, BFD_TAKEOFF_Z, /*arriveRadius*/ 4.0f,
                      /*gateEntry*/ 0, /*hook*/ 0, /*eventId*/ 6),
        MakeObjective(OBJ(1), /*encounterIndex*/ 1, 48, "Dive into the passage to Lady Sarevess",
                      BFD_PASSAGE_LAKE.x, BFD_PASSAGE_LAKE.y, BFD_PASSAGE_LAKE.z, /*arriveRadius*/ 6.0f,
                      /*gateEntry*/ 0, /*hook*/ 0, /*eventId*/ 1),
        MakeObjective(OBJ(2), /*encounterIndex*/ 2, 48, "Swim back to the Pool of Ask'ar",
                      BFD_PASSAGE_CHAMBER.x, BFD_PASSAGE_CHAMBER.y, BFD_PASSAGE_CHAMBER.z, /*arriveRadius*/ 6.0f,
                      /*gateEntry*/ 0, /*hook*/ 0, /*eventId*/ 2),
        MakeObjective(OBJ(4), /*encounterIndex*/ 5, 48, "Clear the temple's walkway",
                      BFD_WALKWAY_X, BFD_WALKWAY_Y, BFD_WALKWAY_Z, /*arriveRadius*/ 6.0f,
                      /*gateEntry*/ 0, /*hook*/ 0, /*eventId*/ 9),
        MakeObjective(OBJ(3), /*encounterIndex*/ 7, 48, "Light the Fires of Aku'mai",
                      BFD_FIRES_X, BFD_FIRES_Y, BFD_FIRES_Z, /*arriveRadius*/ 8.0f,
                      /*gateEntry*/ 0, /*hook*/ 0, /*eventId*/ 5),
    };
    t.push_back(std::move(p));
}

// The stop's boundary (dungeons WD9d): all four fires lit and the portal not yet open is the wave phase, whose kills
// the instance counts in memory only; a reload would leave the portal shut for good. Instance data, read through the
// script's GetData (the core's override, added for this check).
bool BlackfathomDeepsStopBoundaryHolds(Map* map)
{
    InstanceMap* const instance = map ? map->ToInstanceMap() : nullptr;
    InstanceScript* const script = instance ? instance->GetInstanceScript() : nullptr;
    if (!script)
        return true;
    for (uint32 const fire : {BFD_TYPE_FIRE1, BFD_TYPE_FIRE2, BFD_TYPE_FIRE3, BFD_TYPE_FIRE4})
        if (script->GetData(fire) != BFD_STATE_DONE)
            return true;
    return script->GetData(BFD_TYPE_AKU_MAI_EVENT) == BFD_STATE_DONE;
}
