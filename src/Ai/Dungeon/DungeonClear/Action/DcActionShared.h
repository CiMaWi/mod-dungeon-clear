/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCACTIONSHARED_H
#define _PLAYERBOT_DCACTIONSHARED_H

// Cross-family helper layer for the DungeonClear action files. When the single
// 4,600-line DungeonClearActions.cpp was split along its four family seams
// (advance / engage / pull / follower), the anonymous-namespace helpers and
// tuning constants that more than one family used could no longer be file-local.
// They live here in namespace DcActionShared, declared once and defined in
// DcActionShared.cpp; each family .cpp does `using namespace DcActionShared;`
// so the call sites read exactly as they did before the split.

#include <list>
#include <optional>
#include <string>
#include <unordered_set>

#include "Define.h"
#include "GroupPurposeRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcOptionalBossRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunRowRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWalkOutRules.h"

struct DcRunState;
class Creature;
class Map;
class PlayerbotAI;
class Player;
class Unit;
class AiObjectContext;
class DcApproachState;
struct DungeonBossInfo;
struct DungeonEncounter;

namespace DcActionShared
{
    // --- Shared tuning constants (used by >=2 families) --------------------

    // COMBAT-priority movement can't be interrupted by the bot's own combat
    // reflexes (see DungeonClearAdvanceAction). Only use it for the final
    // approach within this distance of attack range; past that, approach at
    // NORMAL so the tank stops to fight packs it aggros en route instead of
    // plowing through them to a locked target.
    inline constexpr float DC_COMBAT_APPROACH_RANGE = 10.0f;

    // Long-path cache TTL. Most bosses hold a fixed position, so a longer TTL
    // is safe; rebuild costs are bounded (~8 PathGenerator calls × sub-ms each).
    // Keeping the TTL short keeps stale paths from outlasting edge cases like
    // portal traversal or stuck-teleport recovery. A boss that relocates within
    // the TTL is handled out-of-band by DC_LONG_PATH_RETARGET_DIST.
    inline constexpr uint32 DC_LONG_PATH_TTL_MS = 15 * 1000;

    // How far the effective boss target may drift from the position the cached
    // long-path was built toward before EnsureLongPath forces an early rebuild,
    // ahead of the TTL. Advance feeds the boss's LIVE position when it is
    // loaded, so a pool-spawn / wandering boss (e.g. the Wailing Caverns
    // Disciples, which spawn at one of several pooled anchors and rarely sit on
    // the one BossSpawnIndex picked) gets a route to where it actually is — and
    // the moment its live position streams in far from the static anchor the
    // first build used, the path retargets instead of walking the wrong way for
    // the full TTL ("goes the wrong direction, then says the way is blocked").
    // Above minor patrol jitter so a pacing boss doesn't thrash rebuilds; the
    // direct-pursuit shortcut already handles the close-range (<=80yd, LOS)
    // tracking, so this only governs the long-range approach.
    inline constexpr float DC_LONG_PATH_RETARGET_DIST = 15.0f;

    // Commit-timeout for the loot yield, shared by the tank's advance yield and
    // the follower's follow-tank yield. After a pull the tank holds until the
    // WHOLE party has finished looting (see the advance loot-yield block), and
    // each follower steps off follow to walk in to its own corpses — both for
    // at most this long. Past it the tank force-advances toward the next boss
    // and followers resume following, instead of the party parking forever on a
    // corpse it can't finish (group-loot rolls pending, bags full, un-pickable).
    // 15s comfortably covers several members each walking in from lootDistance
    // (15yd / ~7yd/s ≈ 2s) and grabbing multiple items, while still bounding a
    // wedge. This is the "reasonable timeout, then move on" window.
    inline constexpr uint32 DC_LOOT_YIELD_TIMEOUT_MS = 15 * 1000;

    // How long a loot the bot abandoned (its yield above timed out on it) stays
    // on the per-corpse give-up list. While listed, DungeonClearUtil::Strip-
    // SkippedLoot keeps it out of both the loot flags and stock's nearest-target
    // pick, so the bot walks away (follow/advance) instead of re-committing to
    // it the instant it drifts back within lootDistance — the corpse<->tank /
    // chest<->path ping-pong. Long enough that the party has moved on by the
    // time it lapses; short enough to retry once in case a pending group roll
    // resolved in the meantime.
    inline constexpr uint32 DC_LOOT_GIVEUP_TTL_MS = 60 * 1000;

    // Camp cutoff: how long the bot may stand within interaction range of ONE
    // plain corpse (can-loot true) before we treat its loot as un-finishable and
    // skip it (see DcLootPolicy::MaybeGiveUpCampedLoot). Unlike the yield
    // timeout above — which budgets for walking in from lootDistance — this
    // clock starts only once the bot has arrived, where a real pickup resolves
    // in a tick or two. Bots park on corpses whose loot they can never take
    // (group-roll items pending a real player's roll, items reserved for others,
    // bags full); without this they burned the full 15s yield timeout on each
    // such corpse, and the tank — which holds its advance while any follower is
    // looting — stalled the whole party for it. 3s clears a normal auto-loot
    // comfortably while cutting the dead time on a stuck corpse 5x.
    inline constexpr uint32 DC_LOOT_CAMP_TIMEOUT_MS = 3 * 1000;

    // Optional pre-attack ranged pull. Fire one class-appropriate cast at
    // the engage target before the existing auto-attack engagement runs.
    // If the cast lands, the tank gets the threat lead that auto-attack
    // alone never provides. If anything fails (cooldown, silenced, target
    // out of range, spell not known) we just fall through to auto-attack
    // — the existing reliable path is never replaced. Set to false to
    // restore previous behavior exactly.
    inline constexpr bool  DC_TRY_PULL_SPELL = true;
    // Tight settle tolerance to a follower's individual (fuzzed) camp slot. Much
    // smaller than the shared hold radius so the bot actually travels the last
    // 1-2yd onto its distinct slot — otherwise it would park the instant it
    // crossed the 4yd shared radius and the per-bot variance would never show.
    // The slot is navmesh-validated and players don't physically block one
    // another, so settling this close is always reachable.
    inline constexpr float DC_PULL_SLOT_RADIUS = 1.0f;

    // --- Shared helpers (used by >=2 families) -----------------------------


    // The class opener resolved to a concrete spell the BOT has actually LEARNED.
    struct ResolvedPullSpell
    {
        uint32 spellId;
        float  minRange;
        float  maxRange;
    };

    // Resolve the opener for `target` to a spell id the TANK has trained, or
    // nullopt. Used by the engage walk-in (EngageDirect) and the advanced pull.
    std::optional<ResolvedPullSpell> ResolvePullSpell(PlayerbotAI* botAI, Player* bot, Unit* target);

    // The one success reason: DisableDungeonClear called with exactly this
    // string means the run ended because every boss died. Shared so the
    // all-cleared action and the `.dc test` harness classifier can never
    // drift apart on the wording.
    inline constexpr char kReasonAllCleared[] = "All bosses cleared!";
    // A member is not coming back and too few are left to go on (dungeons-4 WJ1b)
    inline constexpr char kReasonShortHanded[] =
        "A member is not coming back and too few are left \xe2\x80\x94 dungeon clear ended.";

    // The source of the event a start from outside the party hands `dc on` (StartPartyRun: the console's `.dc start
    // <bot>`, dungeons WD1b): it has no owner, and
    // IsAuthorized accepts it only for a party whose members are all bots (IsAllBotParty), so a party with a real
    // player is never started from outside.
    inline constexpr char kConsoleStartSource[] = "dc console";
    // The start of a dungeon purpose's party by the purpose itself (the driver's once-a-second pass, groups-3 GC14):
    // it and the resume below are accepted for the party of a purpose with a person too (AcceptsParty).
    inline constexpr char kPurposeStartSource[] = "dc purpose";
    // The same start for a run that goes on across a server stop (dungeons WD9d, DcRunStop's `resume`): accepted alike,
    // it writes no second `start` row (the coordinator writes `resumed`), and the resume then sets the carried
    // progress and the run's start stamp.
    inline constexpr char kResumeStartSource[] = "dc resume";

    // Whether the group member counts as a bot, logged in or not (DcWipeRules::CountsAsBot). No database query.
    bool IsBotMember(ObjectGuid guid);

    // True when `bot` is in a group and every member of it counts as a bot. Any thread.
    bool IsAllBotParty(Player* bot);

    // Whether `bot`'s party is the party of a dungeon purpose with a person (any thread, from the published view).
    bool IsPersonsDungeon(Player* bot);

    // Whether a start without an owner from `source` may take `bot`'s party (DcPartyRunRules::Accepts): any thread,
    // from the published view of the purposes
    bool AcceptsParty(Player* bot, std::string const& source);

    // What StartPartyRun did: `started` when the run goes (started now or already running); `text` the console's
    // reply after the bot's name: `ok, leader=X map=M instance=I together=N/M`, `ok, already running, ...` or
    // `refused: <why>`, then with its word (dungeons-4 WJ23b).
    struct PartyStart
    {
        bool started = false;
        std::string text;
        GroupPurposeRules::StartWord word = GroupPurposeRules::StartWord::None;
    };

    // World thread: starts the run of `bot`'s party (AcceptsParty) as a member's `dc on` would, from outside the
    // instance or inside; the `dc on` (kConsoleStartSource, wing token `wing`, empty for the module's pick) goes to the
    // party's leading tank, which must stand in a dungeon. A running run is left alone: a second `dc on` would reset
    // it. `source`: kConsoleStartSource, kPurposeStartSource, or kResumeStartSource for a resume across a server stop.
    PartyStart StartPartyRun(Player* bot, std::string const& wing, char const* source = kConsoleStartSource);

    // The DungeonRun `boss` row of the run in `map` (dungeons WD1b), after the instance credited an encounter that
    // changed its completed mask: written on the run owner, index = the bosses of the run down, value = the run's
    // roster size. No run in the map, no row. Called on the map's thread (the core's encounter hook).
    // The credit also arms the run's `section` row (dungeons WD29): `encounters` is the map's encounter list the
    // credit read, `creditedBits` the kill bits of its entries the credit matched; the section of the run's roster
    // they end is written by DcRunStop::NoteFights at the party's next fight start (none after the last section),
    // a section still pending at the next section boss's credit by this call.
    // While the owner is on its way back a member inside writes the rows, on itself.
    void WriteBossRow(Map* map, uint32 completedMask, std::list<DungeonEncounter const*> const* encounters,
                      uint32 creditedBits);

    // The attempt at an optional boss failed (water-movement WM17b): with one as the run's target it goes on the run's
    // skip set, its `gave_up` row is written and its section counts as passed. False: nothing was given up. On the
    // map's thread; from the target picker, a wipe, and the places that would end the run otherwise.
    bool GiveUpOptionalBoss(PlayerbotAI* ownerAI, Map* map, DcOptionalBossRules::Lost lost);
    // The same, its rows on `speaker`: any member inside, while the owner is on its way back
    bool GiveUpOptionalBoss(Player* speaker, Map* map, DcOptionalBossRules::Lost lost);

    // The run passes the boss over: into the skip set of its owner, or (`owner` null: on its way back) kept in the run
    // until the owner rises and takes it (TakePassedOver).
    void PassOver(DcRunState& run, Player* owner, uint32 entry);
    void TakePassedOver(PlayerbotAI* ownerAI);

    // Before a boss under water, on the leader, out of a fight: each member near it whose breath the way down and the
    // fight ask too much of takes its own breathing (its spell or item, mod-playerbots' WM19 rule). Once a second.
    void PrepareBreath(Player* leader, Creature const* boss);

    // The run's place for its wipe rows (dungeons WD3b): the bosses of the run's roster down in `map`'s instance,
    // counted as the boss row counts them. 0 before the first kill.
    // `speaker`: any member of the party inside.
    uint32 RunPoint(PlayerbotAI* speakerAI, Map* map);
    uint32 RunPoint(Player* speaker, Map* map);

    // The way out begins (dungeons WD3a): every living member bot of the party in the driver's instance gets its exit
    // state, decided and walked on its own tick. A party with a player only once its purpose's facts say `ends`
    // (groups-3 GC18); members on the driver's map only (same map thread). Called after DisableDungeonClear, whose
    // Reset would clear it. Defined with the leave action.
    // door: the exit trigger the leader chose for the party (the way out's door, dungeons WD25-i); 0: the driver
    // chooses it here, once, and every member takes it (chooseDoor false: the run's end asked already, none found).
    // handed: the members (guids) that have their way already; they keep it, and the others are added.
    void BeginLeaving(Player* driver, uint32 door = 0, bool chooseDoor = true,
                      std::unordered_set<uint32>* handed = nullptr);

    // The party's way out as the run's last leg (dungeons WD25-i, WD.39; DcWalkOutRules). ChoosePartyDoor: the
    // leader's one choice of the door (routes to the nearest doors, from the driver, else from each living member);
    // false: no route reaches one. BeginWayOut: the run goes on to that door, ending there with `end`.
    bool ChoosePartyDoor(Player* driver, DcWalkOutRules::Leg& leg);
    void BeginWayOut(PlayerbotAI* ownerAI, DcWalkOutRules::Leg leg, DcWalkOutRules::LegEnd end);

    // Tear the run down: clears every "dungeon clear *" value and announces the
    // reason. Mode goes disabled. Every run-end path funnels through here, so
    // this is also where the `.dc test` harness observes the run ending (see
    // DcTestRunManager::OnRunDisabled — a no-op outside a monitored test run).
    //
    // `end` is how the run ends for its DungeonRun end row (DcRunRowRules::EndRowWord), written once, when a run was
    // enabled: Done for all cleared, the death funnel's wipe or failure, Abandoned for a run switched off, skipped to
    // its end or left, None where the run moves to another tank. Every caller names it (dungeons-2 WE1), and an
    // Abandoned or Failed end names its `cause` too (DcRunRowRules::kCause*, DeathCause): `end abandoned left_map`.
    // Every end but None tells the party's dungeon purpose (DcRunRowRules::OutcomeOf).
    void DisableDungeonClear(PlayerbotAI* botAI, std::string const& reason, DcRunRowRules::End end,
                             char const* cause = nullptr);

    // The same on the instance's thread while the run's owner is outside (the party's last wipe): the rows on `bot`,
    // a member inside, a person where nobody else saw the wipe. The owner's own settings are reset by DropLostRun.
    void EndRunWithoutOwner(Player* bot, Map* map, std::string const& reason, DcRunRowRules::End end,
                            char const* cause = nullptr);

    // The run's owner gave up its way back: the bot, a tank inside, drives the run on as it stands, with the places the
    // last owner passed and skipped. What belonged to that one's walk begins anew.
    void TakeRunOver(PlayerbotAI* botAI);

    // A bot whose run went on or ended without it (another tank took it over, EndRunWithoutOwner) never passed
    // DisableDungeonClear: its pull settings, daze immunity, approach state and place among the pushed tanks are reset
    // here. World thread, from the strategy gate's sweep; one look when there is nothing to do.
    void DropLostRun(PlayerbotAI* botAI);

    // The party cannot go on: `row` (a `stuck ...` word) at the run's place, written on the run's owner. `required`:
    // the run ends failed with `say` and `cause`, and the party walks out.
    void EndStuckRun(Player* bot, PlayerbotAI* botAI, std::string const& row, bool required, std::string const& say,
                     char const* cause);

    // Mode stays enabled; set a stall reason the fallback trigger / `dc status`
    // read, announced once per reason change.
    void StallDungeonClear(PlayerbotAI* botAI, std::string const& reason);

    // StallDungeonClear for the door-blocked action: the reason is marked as the
    // door's, so the blocking-door value clears it the moment it stops naming a
    // door (see DcApproachState::doorOwnsStallReason).
    void StallDungeonClearForDoor(PlayerbotAI* botAI, std::string const& reason);

    // Clear the stall + last-said reason.
    void ClearStall(AiObjectContext* ctx);

    // Record the navigation micro-activity token for the addon status poll.
    void SetPhase(AiObjectContext* ctx, std::string const& phase);

    // Party is gathered + rested + no outstanding loot: safe to start the next
    // pull / engage the next boss.
    bool IsBetweenPullsReady(Player* bot, AiObjectContext* context);

    // Build (or refresh) the long-range route to `target` and cache it on the
    // approach state; the advance ladder and the engage fallbacks both call it.
    void EnsureLongPath(Player* bot, AiObjectContext* ctx, DcApproachState& appr,
                        DungeonBossInfo const& target);

    // Turn the bot to face `unit` if it is not already roughly facing it.
    void DcFaceIfNeeded(Player* bot, Unit* unit);

    // Is the bot standing in a damaging ground effect right now?
    //
    // Every rung that RECALLS a bot to a fixed point has to ask this first, because a
    // recall and a step-out are two correct rungs that can want incompatible places:
    // the step-out has to leave the effect, the recall has to return to the camp, and
    // when the effect is ON the camp neither can yield. The recall is the one that
    // gives, on the simple grounds that the step-out is answering damage.
    //
    // Reads the stock "area debuff" value, which returns the negative dynamic-object
    // aura the bot CURRENTLY HAS — so it is false the moment the bot is clear, and
    // the recall re-arms by itself one tick later.
    bool DcInGroundEffect(AiObjectContext* ctx);

    // A PULL MANEUVER OWNS THE TANK — the ACTION-side half of the stand-down the
    // route triggers (DungeonClearIdleTrigger / DungeonClearAtBossTrigger) already
    // perform. Call it at the top of any rung whose destination is the ROUTE (the
    // next boss), before it issues movement; it returns true when that rung must
    // stand down, and logs why.
    //
    // It has to be re-asked here because a trigger cannot un-queue an action. The
    // engine's queue is a member and survives ticks: a basket is pushed when its
    // trigger fires and is consumed only when its action is finally popped —
    // which, while a pull maneuver runs, it is not. The pull rung (relevance 35)
    // executes and BREAKS the action loop every tick, so a route basket pushed on
    // the tick the pull committed just sits there, outliving the trigger that
    // pushed it.
    //
    // It gets its turn on the first tick BOTH pull rungs go dark, and there is
    // exactly one such tick per pull: the one right after a RANGED tag. Combat has
    // started, so DungeonClearPullTrigger (non-combat) returns !IsInCombat() ==
    // false; the bot has not been flipped onto the combat engine yet (engine
    // transitions are action-driven, not derived from the combat flag), so
    // DungeonClearPullManeuverTrigger cannot run either. The stale route basket is
    // then the top live rung, and what it does with the tick is drive the tank at
    // the boss — forward into the room the pull is dragging out of.
    //
    // Live (tr-20260803-194800-14, Magisters' Terrace, Selin's east guard pack):
    //   19:52:08 advanced-pull: ranged tag spell 16857 at 28.8yd
    //   19:52:08 advance window: leg 0 violates bystander sphere ... (r=28.1)
    //            -> too close to honour, gliding 10 -> 10 pts
    //   19:52:08 spline issued: 10 pts, 37.3yd, delay=5000ms,
    //            from=(210.9,9.1,-2.8) to=(242.7,19.7,-0.8)
    //   19:52:09 advanced-pull: aggro confirmed at 44.7yd from camp -> dragging
    //   19:52:15 scripted-pull: drag lost ground to camp (26.2yd vs best 22.6)
    //            — something else is driving the tank
    // The window it glided through was KNOWN to cross a bystander's aggro sphere
    // and was honoured anyway ("too close to honour") — which is what wakes the
    // packs the plan exists to leave alone, and is the reported "runs forward into
    // the room aggroing everything". Exactly ONE advance execution, on exactly the
    // tick both pull rungs were dark: the signature of a queued basket, not of a
    // trigger passing. S1448 closed the trigger and the same spline came back,
    // because the trigger was never the way in.
    //
    // Mirrors BOTH of the triggers' gates, not just the scripted one: the tag ->
    // drag handoff window is identical for an ordinary advanced pull and for a
    // pull-back, and so is the damage a boss-bound glide does inside it.
    bool PullOwnsTheTank(Player* bot, AiObjectContext* ctx, char const* rung);
}  // namespace DcActionShared

#endif
