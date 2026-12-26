/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCVALUEKEYS_H
#define _PLAYERBOT_DCVALUEKEYS_H

// Symbolic names for every engine value the dungeon-clear module reads or writes.
//
// The playerbots AiObjectContext resolves values by string name; a misspelled or
// renamed key is NOT a compile error — GetValue<T>("typo") silently returns a
// default-constructed value. Every `GetValue<T>(...)`/`AI_VALUE(...)` call site and
// every value *creator* (DungeonClearValueContext) and value *constructor* uses a
// constant from here, so a typo or rename becomes a compile error and the producer
// and all consumers share one symbol. The underlying string values are unchanged —
// this is a naming layer, not a behavior change.
//
// Arrays, not `char const*`: AI_VALUE and its kin read a name that is a constant char array by handle (a slot of the
// context, mod-playerbots Playerbots.h) and any other name by string. GetValue<T>(key) still reads by name.
// - A call site keeps the first name it reads: never hand the macros an array that can differ from call to call
//   (`c ? DcKey::A : DcKey::B` of equal lengths, a `char const (&)[N]` parameter).
// - A read by handle may write the context's slots, so it is for the thread that updates the bot (its own engines) and
//   for the world thread. What a map thread reads off ANOTHER bot's context stays by name (DcRun::Of, the leader's
//   values), and so do the bodies of the value classes' Calculate(): they run on the reader's thread, and
//   DcLeaderSignal::FindRunOwner matches the map id, not the instance.
//
// Scope: DungeonClear-owned VALUES only. Trigger/action/strategy names are a separate
// namespace (they fail loud at runtime as "unknown action", unlike values) and are
// not covered here.
namespace DcKey
{
    // --- DungeonClear-owned values (registered by DungeonClearValueContext) -------
    inline constexpr char DungeonBosses[]                = "dungeon bosses";
    inline constexpr char NextDungeonBoss[]              = "next dungeon boss";
    inline constexpr char LiveBoss[]                     = "dungeon clear live boss";
    // Leader-owned run-level state (enabled, paused + pause cluster, selected-boss
    // override, the two leader-fight latches) consolidated into one DcRunState value
    // — see DcRunState.h. The former standalone "dungeon clear enabled/paused/pause
    // reason/paused door/selected boss" values were folded in; access via DcRun::Of.
    inline constexpr char RunState[]                     = "dungeon clear run state";
    inline constexpr char Skipped[]                      = "dungeon clear skipped";
    inline constexpr char ClearedAnchors[]               = "dungeon clear cleared anchors";
    inline constexpr char SeenBosses[]                   = "dungeon clear seen bosses";
    inline constexpr char SeenDueEvents[]                = "dungeon clear seen due events";
    // The empty raid-icon name, and the only reason it exists: RtiTargetValue reads
    // its icon out of a NAMED string value, so a DPS picker constructed against a
    // value that always reads "" resolves icon index -1 and skips the raid-mark
    // short-circuit entirely. That is how DungeonClearDpsTargetValue reruns the
    // stock pick with the icon disarmed — see its header.
    inline constexpr char NoRti[]                        = "dungeon clear no rti";
    inline constexpr char StickyBoss[]                   = "dungeon clear sticky boss";
    inline constexpr char RunInstance[]                  = "dungeon clear run instance";
    inline constexpr char StallReason[]                  = "dungeon clear stall reason";
    inline constexpr char LastSaidReason[]               = "dungeon clear last said reason";
    inline constexpr char Phase[]                        = "dungeon clear phase";
    inline constexpr char FallbackTarget[]               = "dungeon clear fallback target";
    inline constexpr char PartyTank[]                    = "dungeon clear party tank";
    inline constexpr char LongPath[]                     = "dungeon clear long path";
    inline constexpr char CurrentHop[]                   = "dungeon clear current hop";
    // Endpoint of the last escort glide DC itself issued (DcMovement::SplinePath),
    // so the stop helpers can tell DC's glide from anyone else's ESCORT generator.
    // See DcMovement::DcGlideRecord.
    inline constexpr char GlideRecord[]                  = "dungeon clear glide record";
    // Diagnostic heartbeat, 0 == never. Written only by DcTickHeartbeat, read
    // only by the teardown snapshot; nothing steers off it. See DcTickMemo.h.
    inline constexpr char LastTickMs[]                   = "dungeon clear last tick ms";
    inline constexpr char FarTargets[]                   = "dungeon clear far targets";
    inline constexpr char Hazards[]                      = "dungeon clear hazards";
    // Ground pools (persistent-area-aura DynamicObjects) near the bot. A SEPARATE
    // key from Hazards because the guids resolve through a different accessor —
    // ObjectAccessor::GetDynamicObject, not GetUnit — and a DynamicObject guid
    // fed to the unit resolver is a silent nullptr, i.e. a hazard that reads as
    // clean ground. See DungeonClearGroundHazardsValue.
    inline constexpr char GroundHazards[]                = "dungeon clear ground hazards";
    // Ground TRAPS (GameObjects) near the bot — the Shattered Halls Blaze. A
    // third key for the third resolver: a GameObject guid is neither a Unit nor a
    // DynamicObject, so both of the accessors above return nullptr on it and the
    // fire reads as clean ground. See DungeonClearTrapHazardsValue.
    inline constexpr char TrapHazards[]                  = "dungeon clear trap hazards";
    inline constexpr char RoomTrashRemaining[]           = "dungeon clear room trash remaining";
    inline constexpr char BlockingDoor[]                 = "dungeon clear blocking door";
    inline constexpr char EngageTrashTarget[]            = "dungeon clear engage trash target";
    inline constexpr char FollowerState[]                = "dungeon clear follower state";
    inline constexpr char SwimState[]                    = "dungeon clear swim state";
    inline constexpr char ChainState[]                   = "dungeon clear chain state";
    inline constexpr char LootSkip[]                     = "dungeon clear loot skip";
    inline constexpr char LootCampGuid[]                 = "dungeon clear loot camp guid";
    inline constexpr char LootCampStart[]                = "dungeon clear loot camp start";
    inline constexpr char FollowedTank[]                 = "dungeon clear followed tank";
    inline constexpr char PullMode[]                     = "dungeon clear pull mode";
    inline constexpr char PullModeCurrent[]              = "dungeon clear pull mode current";
    inline constexpr char PullTarget[]                   = "dungeon clear pull target";
    inline constexpr char HealTarget[]                   = "dungeon clear heal target";
    inline constexpr char PullSetting[]                  = "dungeon clear pull setting";
    inline constexpr char PullContext[]                  = "dungeon clear pull context";
    inline constexpr char ApproachState[]                = "dungeon clear approach state";
    inline constexpr char HandIn[]                       = "dungeon clear hand in state";
    inline constexpr char TickMemo[]                     = "dungeon clear tick memo";
    inline constexpr char EventProgress[]                = "dungeon clear event progress";
    inline constexpr char ConditionalEventProgress[]      = "dungeon clear conditional event progress";

    // --- Stock-playerbots values we consume --------------------------------------
    // Mirrored here so the runtime dependency on upstream value names is greppable
    // in one place (a rename upstream is a silent break — Plan 4's startup existence
    // probe would key off these).
    namespace Stock
    {
        inline constexpr char CurrentTarget[]          = "current target";
        inline constexpr char PossibleTargets[]        = "possible targets";
        inline constexpr char Attackers[]              = "attackers";
        inline constexpr char DpsTarget[]              = "dps target";
        inline constexpr char DpsAoeTarget[]           = "dps aoe target";
        inline constexpr char LootTarget[]             = "loot target";
        inline constexpr char NearestLoot[]            = "nearest loot";
        inline constexpr char AvailableLoot[]          = "available loot";
        inline constexpr char HasAvailableLoot[]       = "has available loot";
        inline constexpr char CanLoot[]                = "can loot";
        inline constexpr char PartyToHeal[]            = "party member to heal";
        inline constexpr char LastMovement[]           = "last movement";
        inline constexpr char SpellId[]                = "spell id";
        inline constexpr char SelfTarget[]             = "self target";
        inline constexpr char Health[]                 = "health";
        inline constexpr char BagSpace[]               = "bag space";
        // The negative dynamic-object aura the bot is standing in RIGHT NOW (null
        // when it is on clean ground). AreaDebuffValue only returns an aura the bot
        // actually has, so it is an "am I in it", not an "is one nearby" — which is
        // exactly the question a camp leash has to ask before hauling anyone home.
        inline constexpr char AreaDebuff[]             = "area debuff";
    }
}

#endif
