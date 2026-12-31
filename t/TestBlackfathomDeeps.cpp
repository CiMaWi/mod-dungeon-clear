/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"

#include <array>
#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Data/DcEventDoorRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonEventRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonEventTables.h"
#include "Ai/Dungeon/DungeonClear/Overrides/BossRosterRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcOptionalBossRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPartyWideChain.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.h"

// Blackfathom Deeps (map 48): the pure kernels behind the party-wide chains
// (the follower release rule, the fall volume, the
// pooled-spawn resolution) and the shape of the
// authored events + the roster patch.

namespace
{
    constexpr uint32 BFD = 48;

    DungeonEvent const* Ev(uint32 id)
    {
        DungeonEvent const* ev = DungeonEventRegistry::Find(BFD, id);
        EXPECT_NE(ev, nullptr) << "map 48 event " << id << " is not registered";
        return ev;
    }

    struct WaveCreature
    {
        uint32 entry;
        float distance;
        bool reachable{true};
        bool summoned{true};
        bool alive{true};

        uint32 GetEntry() const { return entry; }
        bool IsAlive() const { return alive; }
        bool IsSummon() const { return summoned; }
    };

    struct FireAnchor
    {
        float GetDistance(WaveCreature const* creature) const { return creature->distance; }
        bool IsWithinDist(WaveCreature const* creature, float range) const
        {
            return GetDistance(creature) < range;
        }
        bool InSamePhase(WaveCreature const*) const { return true; }
    };

    WaveCreature const* ScanWave(EventStep const& step,
                                std::initializer_list<WaveCreature const*> creatures,
                                bool requireReachable)
    {
        auto eligible = [=](WaveCreature const* candidate)
        {
            return !requireReachable || candidate->reachable;
        };
        float range = step.radius;
        WaveCreature const* target = nullptr;
        for (WaveCreature const* creature : creatures)
            if (DcEventCreatureSearch::Consider(FireAnchor{}, creature, step, range, eligible))
                target = creature;
        return target;
    }
}

// --- DcChainRelease ----------------------------------------------------------

TEST(DcChainRelease, ReleaseAfterStepIsTheFirstJump)
{
    DungeonEvent const* puzzle = Ev(6);
    ASSERT_NE(puzzle, nullptr);
    // MoveTo take-off(0), Jump 1(1), walk(2) ...: a follower starts once the bot
    // ahead is PAST step 1, i.e. has landed on the ridge and is walking it.
    EXPECT_EQ(DcChainRelease::ReleaseAfterStep(*puzzle), 1u);

    DungeonEvent const* swim = Ev(1);
    ASSERT_NE(swim, nullptr);
    // No hop to keep clear: a follower dives as soon as the bot ahead has left the start.
    EXPECT_EQ(DcChainRelease::ReleaseAfterStep(*swim), 0u);
}

TEST(DcChainRelease, ThreeFollowersReleaseOneStoneApart)
{
    using namespace DcChainRelease;
    uint32 const after = 2;
    uint32 const spacing = 8000;

    // Leader not started: nobody goes.
    Ahead leader;
    EXPECT_FALSE(MayStart(leader, after, 1000, spacing));
    leader.known = true;
    EXPECT_FALSE(MayStart(leader, after, 1000, spacing));

    // Leader on the rim (step 1) / on A's hop (step 2): follower 1 waits.
    leader.startedMs = 1000;
    leader.stepIndex = 1;
    EXPECT_FALSE(MayStart(leader, after, 2000, spacing));
    leader.stepIndex = 2;
    EXPECT_FALSE(MayStart(leader, after, 3000, spacing));
    // Leader landed A, now on B's hop (step 3): follower 1 is released.
    leader.stepIndex = 3;
    EXPECT_TRUE(MayStart(leader, after, 4000, spacing));

    // Follower 2 keys on follower 1, not on the leader: still waiting while
    // follower 1 is on the rim ...
    Ahead f1;
    f1.known = true;
    f1.startedMs = 4000;
    f1.stepIndex = 1;
    EXPECT_FALSE(MayStart(f1, after, 5000, spacing));
    // ... released once it has left stone A ...
    f1.stepIndex = 3;
    EXPECT_TRUE(MayStart(f1, after, 6000, spacing));
    // ... or when it finished, or by the time-spacing fallback.
    Ahead f2;
    f2.known = true;
    f2.startedMs = 6000;
    f2.stepIndex = 1;
    EXPECT_FALSE(MayStart(f2, after, 10000, spacing));
    EXPECT_TRUE(MayStart(f2, after, 14000, spacing));
    f2.done = true;
    EXPECT_TRUE(MayStart(f2, after, 6500, spacing));
}

// --- DcFallVolume ------------------------------------------------------------

TEST(DcFallVolume, ClassifiesPoolTakeOffIslandsAndLanding)
{
    DungeonEvent const* puzzle = Ev(6);
    ASSERT_NE(puzzle, nullptr);
    DcFallVolume const& f = puzzle->fall;
    ASSERT_TRUE(f.enabled);
    // In the pool: inside the cavern box, below the water line — including the
    // gaps between the islands and the water at the foot of the pocket's ramp.
    EXPECT_TRUE(f.Contains(-300.0f, 60.0f, -59.0f));
    EXPECT_TRUE(f.Contains(-344.0f, 46.0f, -59.0f));
    EXPECT_TRUE(f.Contains(-357.1f, 33.1f, -58.1f));
    // On the take-off / an island / the landing: above the water line.
    EXPECT_FALSE(f.Contains(-360.27f, 34.96f, -53.09f));
    EXPECT_FALSE(f.Contains(-337.57f, 43.21f, -53.12f));
    EXPECT_FALSE(f.Contains(-323.65f, 50.43f, -53.12f));
    EXPECT_FALSE(f.Contains(-314.77f, 68.71f, -53.57f));
    // Deep but outside the cavern box (the lake beyond the tunnel): not a fall.
    EXPECT_FALSE(f.Contains(-400.0f, 200.0f, -66.0f));
    // Disabled volume never matches.
    DcFallVolume off;
    EXPECT_FALSE(off.Contains(-300.0f, 60.0f, -59.0f));
}

TEST(DcFallVolume, ArmedFromTheFirstHopNotOnTheApproachSwim)
{
    DungeonEvent const* puzzle = Ev(6);
    ASSERT_NE(puzzle, nullptr);
    // Step 0 is the approach: a follower may still be swimming it, through
    // the very water the volume covers. Armed from jump 1 on.
    EXPECT_FALSE(DcPartyWideChain::FallArmed(*puzzle, 0));
    for (uint32 i = 1; i < puzzle->steps.size(); ++i)
        EXPECT_TRUE(DcPartyWideChain::FallArmed(*puzzle, i)) << "step " << i;

    // A chain of walks and dives alone has no hop: it never arms the volume.
    DungeonEvent chain;
    EventStep move;
    move.kind = EventStepKind::MoveTo;
    chain.steps = {move, move};
    EXPECT_FALSE(DcPartyWideChain::FallArmed(chain, 1));
    chain.steps[1].kind = EventStepKind::Jump;
    EXPECT_TRUE(DcPartyWideChain::FallArmed(chain, 1));
}

// --- pooled spawns -------------------------------------------------------------

TEST(DcPooledSpawn, ResolveLiveSpawnPicksTheOneWithALiveCreatureElseTheFirst)
{
    std::vector<DcSpawnPoint> spawns = {{-622.4f, -10.4f, -22.8f}, {-455.9f, -40.0f, -32.5f},
                                        {-474.2f, -86.9f, -39.9f}};
    auto isNear = [](float x, float y, float) { return std::fabs(x + 455.9f) < 1.0f && std::fabs(y + 40.0f) < 1.0f; };
    EXPECT_EQ(ResolveLiveSpawn(spawns, isNear), 1u);
    auto none = [](float, float, float) { return false; };
    EXPECT_EQ(ResolveLiveSpawn(spawns, none), 0u);
    std::vector<DcSpawnPoint> single;
    EXPECT_EQ(ResolveLiveSpawn(single, isNear), 0u);
}

// --- the authored events ------------------------------------------------------

TEST(DungeonEventBlackfathom, JumpPuzzleIsAPartyWideChainWithAFallVolume)
{
    DungeonEvent const* ev = Ev(6);
    ASSERT_NE(ev, nullptr);
    EXPECT_EQ(ev->activation, EventActivation::Anchored);
    EXPECT_TRUE(ev->persistent);
    EXPECT_TRUE(ev->partyWide);
    EXPECT_TRUE(ev->fall.enabled);
    EXPECT_EQ(ev->fall.maxFalls, 3u);
    // MoveTo take-off, then (Jump, walk) x3 and the final Jump.
    ASSERT_EQ(ev->steps.size(), 8u);
    for (size_t i = 0; i < 8; ++i)
    {
        EventStepKind const want = i % 2 ? EventStepKind::Jump : EventStepKind::MoveTo;
        EXPECT_EQ(ev->steps[i].kind, want) << "step " << i;
        EXPECT_TRUE(ev->steps[i].partyWide) << "step " << i;
        EXPECT_LE(ev->steps[i].radius, 2.0f) << "step " << i;
    }
    // Build() stamps: only the last hop is the last movement step.
    for (size_t i = 0; i < 7; ++i)
        EXPECT_FALSE(ev->steps[i].lastMovementStep) << "step " << i;
    EXPECT_TRUE(ev->steps[7].lastMovementStep);
    // The retry point is the take-off, the final point jump 4's landing (both
    // on mesh) — the user's .gps capture.
    EXPECT_FLOAT_EQ(ev->fall.retryX, ev->steps[0].x);
    EXPECT_FLOAT_EQ(ev->fall.retryY, 34.96f);
    EXPECT_FLOAT_EQ(ev->fall.finalX, ev->steps[7].x);
    EXPECT_FLOAT_EQ(ev->fall.finalY, 68.71f);
}

TEST(DungeonEventBlackfathom, SwimsAreMoveTosByAPointUnderWaterBothWays)
{
    for (uint32 id : {1u, 2u})
    {
        DungeonEvent const* ev = Ev(id);
        ASSERT_NE(ev, nullptr);
        EXPECT_TRUE(ev->persistent) << id;
        EXPECT_TRUE(ev->partyWide) << id;
        ASSERT_EQ(ev->steps.size(), 3u) << id;
        for (EventStep const& s : ev->steps)
            EXPECT_EQ(s.kind, EventStepKind::MoveTo) << id;
        // The server's search dives only where an end of the way is under water: the middle point must stay well under
        // the surface (-56) wherever in its radius a bot arrives.
        EXPECT_LT(ev->steps[1].z + ev->steps[1].radius, -56.0f - 3.0f) << id;
        EXPECT_TRUE(ev->steps[2].lastMovementStep) << id;
    }
    // The way back is the way there reversed.
    DungeonEvent const* there = Ev(1);
    DungeonEvent const* back = Ev(2);
    ASSERT_NE(there, nullptr);
    ASSERT_NE(back, nullptr);
    for (size_t i = 0; i < 3; ++i)
    {
        EXPECT_FLOAT_EQ(back->steps[2 - i].x, there->steps[i].x) << i;
        EXPECT_FLOAT_EQ(back->steps[2 - i].z, there->steps[i].z) << i;
    }
}

// The west packs beside the walkway (world DB spawns) lie within reach of the objective's points, so the party meets
// them on the way it walks and not from the pool.
TEST(DungeonEventBlackfathom, WalkwayObjectivePassesEveryWestPack)
{
    DungeonEvent const* ev = Ev(9);
    ASSERT_NE(ev, nullptr);
    EXPECT_EQ(ev->activation, EventActivation::Anchored);
    EXPECT_EQ(ev->orderIndex, 5u);
    EXPECT_TRUE(ev->persistent);
    ASSERT_EQ(ev->steps.size(), 5u);
    for (EventStep const& s : ev->steps)
        EXPECT_EQ(s.kind, EventStepKind::MoveTo);

    struct Spawn { uint32 guid; float x; float y; };
    Spawn const west[] = {{26328, -793.9f, -59.4f}, {26330, -798.5f, -55.0f}, {26333, -798.3f, -57.0f},
                          {27352, -801.9f, -59.9f}, {27412, -822.2f, -54.7f}, {27414, -817.3f, -57.9f},
                          {27415, -816.2f, -55.4f}};
    for (Spawn const& spawn : west)
    {
        bool passed = false;
        for (EventStep const& s : ev->steps)
            passed = passed || std::hypot(s.x - spawn.x, s.y - spawn.y) <= 20.0f;
        EXPECT_TRUE(passed) << spawn.guid;
    }
}

TEST(DungeonEventBlackfathom, FiresNeverReclickAndWaitForThePortal)
{
    DungeonEvent const* ev = Ev(5);
    ASSERT_NE(ev, nullptr);
    EXPECT_TRUE(ev->persistent);
    EXPECT_FALSE(ev->partyWide);
    ASSERT_EQ(ev->steps.size(), 10u);
    EXPECT_EQ(ev->steps[0].kind, EventStepKind::ClearRadius);
    uint32 const fires[] = {21118, 21119, 21120, 21121};
    uint32 const waves[] = {4825, 4977, 4823, 4978};
    for (int i = 0; i < 4; ++i)
    {
        EventStep const& use = ev->steps[1 + 2 * i];
        EventStep const& kill = ev->steps[2 + 2 * i];
        EXPECT_EQ(use.kind, EventStepKind::UseGameObject) << i;
        EXPECT_EQ(use.goEntry, fires[i]) << i;
        EXPECT_EQ(use.skipIfDataId, 1 + i) << "TYPE_FIRE" << i + 1;
        EXPECT_EQ(use.skipIfDataValue, 3u) << "DONE";
        EXPECT_GE(use.radius, 95.0f) << "the tank can chase a wave away from the fires";
        EXPECT_EQ(kill.kind, EventStepKind::KillCreature) << i;
        EXPECT_TRUE(kill.engage) << i;
        EXPECT_TRUE(kill.summonsOnly) << i;
        EXPECT_EQ(kill.creatureEntry, waves[i]) << i;
        EXPECT_GE(kill.radius, 86.0f) << "both spawn ends sit 43yd out";
    }
    EXPECT_EQ(ev->steps[9].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(ev->steps[9].goEntry, 21117u);
    EXPECT_EQ(ev->steps[9].wantState, 0u) << "GO_STATE_ACTIVE";
    EXPECT_TRUE(DcEventDoorRegistry::IsScriptOnly(21117));
}

TEST(DungeonEventBlackfathom, WaveSeekSkipsNearerUnreachableSummon)
{
    DungeonEvent const* ev = Ev(5);
    ASSERT_NE(ev, nullptr);
    EventStep const& wave = ev->steps.at(6);
    WaveCreature const wrongFloor{4823, 12.0f, /*reachable*/ false};
    WaveCreature const reachable{4823, 34.0f};
    EXPECT_EQ(ScanWave(wave, {&wrongFloor, &reachable}, /*requireReachable*/ true), &reachable);
    EXPECT_EQ(ScanWave(wave, {&reachable, &wrongFloor}, /*requireReachable*/ true), &reachable);
}

TEST(DungeonEventBlackfathom, UnreachableLiveSummonWaitsRatherThanSkippingWave)
{
    DungeonEvent const* ev = Ev(5);
    ASSERT_NE(ev, nullptr);
    EventStep const& wave = ev->steps.at(6);
    WaveCreature const wrongFloor{4823, 12.0f, /*reachable*/ false};
    EXPECT_EQ(ScanWave(wave, {&wrongFloor}, /*requireReachable*/ true), nullptr);
    auto const* remaining = ScanWave(wave, {&wrongFloor}, /*requireReachable*/ false);
    ASSERT_EQ(remaining, &wrongFloor);

    DungeonEventProgress prog;
    prog.BeginEvent(ev->id, 1000);
    prog.stepIndex = 6;
    auto const result = remaining ? StepResult::Running : StepResult::Done;
    EXPECT_EQ(DungeonEventExecutor::Advance(*ev, prog, result, 1200, 30000),
              EventDriveOutcome::Running);
    EXPECT_EQ(prog.stepIndex, 6u);
}

TEST(DungeonEventBlackfathom, WaveSeekKeepsNearestReachableSummon)
{
    DungeonEvent const* ev = Ev(5);
    ASSERT_NE(ev, nullptr);
    EventStep const& wave = ev->steps.at(6);
    WaveCreature const farther{4823, 34.0f};
    WaveCreature const nearer{4823, 12.0f};
    WaveCreature const staticSpawn{4823, 8.0f, /*reachable*/ true, /*summoned*/ false};
    WaveCreature const nextWave{4978, 5.0f};
    EXPECT_EQ(ScanWave(wave, {&farther, &nearer, &staticSpawn, &nextWave},
                       /*requireReachable*/ true), &nearer);
}

TEST(DungeonEventBlackfathom, StaticCrustaceanDoesNotHoldCompletedWaveThree)
{
    DungeonEvent const* ev = Ev(5);
    ASSERT_NE(ev, nullptr);
    EventStep const& wave = ev->steps.at(6);
    WaveCreature const deadSummon{4823, 12.0f, /*reachable*/ true, /*summoned*/ true, /*alive*/ false};
    WaveCreature const lowerFloorSpawn{4823, 50.0f, /*reachable*/ false, /*summoned*/ false};
    auto const* remaining = ScanWave(wave, {&deadSummon, &lowerFloorSpawn},
                                     /*requireReachable*/ false);
    ASSERT_EQ(remaining, nullptr);

    DungeonEventProgress prog;
    prog.BeginEvent(ev->id, 1000);
    prog.stepIndex = 6;
    auto const result = remaining ? StepResult::Running : StepResult::Done;
    EXPECT_EQ(DungeonEventExecutor::Advance(*ev, prog, result, 1200, 30000),
              EventDriveOutcome::Running);
    ASSERT_EQ(prog.stepIndex, 7u);
    EXPECT_EQ(ev->steps[prog.stepIndex].goEntry, 21121u);
}

TEST(DungeonEventBlackfathom, SerrakisIsOptionalAndFiveObjectivesStandInNaturalOrder)
{
    ASSERT_TRUE(BossRosterRegistry::HasPatch(BFD));
    // A stand-in derived roster with the seven real bosses on their DBC bits
    // (DungeonEncounter.dbc, map 48: bit 4 is unused).
    std::vector<DungeonBossInfo> base;
    struct Row { uint32 entry; uint32 bit; char const* name; };
    Row const rows[] = {{4887, 0, "Ghamoo-ra"}, {4831, 1, "Lady Sarevess"}, {6243, 2, "Gelihast"},
                        {12902, 3, "Lorgus Jett"}, {4830, 5, "Old Serra'kis"},
                        {4832, 6, "Twilight Lord Kelris"}, {4829, 7, "Aku'mai"}};
    for (Row const& r : rows)
    {
        DungeonBossInfo b;
        b.entry = r.entry;
        b.encounterIndex = r.bit;
        b.name = r.name;
        b.mapId = BFD;
        base.push_back(b);
    }
    std::vector<DungeonBossInfo> roster = BossRosterRegistry::Apply(BFD, DcDiffKey::Dungeon(DUNGEON_DIFFICULTY_NORMAL), base);
    // Seven bosses plus five objectives.
    ASSERT_EQ(roster.size(), 12u);
    uint32 objectives = 0;
    for (DungeonBossInfo const& b : roster)
    {
        if (b.kind != DungeonAnchorKind::Objective)
            continue;
        ++objectives;
        EXPECT_NE(b.eventId, 0u) << b.name;
        DungeonEvent const* ev = DungeonEventRegistry::Find(BFD, b.eventId);
        ASSERT_NE(ev, nullptr) << b.name;
        EXPECT_EQ(ev->activation, EventActivation::Anchored) << b.name;
        EXPECT_EQ(ev->orderIndex, BossOrderKey(b)) << b.name;
    }
    EXPECT_EQ(objectives, 5u);
    // Kelris before the fires (they stand 9yd from him), the fires right
    // before Aku'mai: roster order is Kelris -> fires objective -> Aku'mai.
    auto indexOf = [&roster](auto pred) -> int
    {
        for (size_t i = 0; i < roster.size(); ++i)
            if (pred(roster[i]))
                return static_cast<int>(i);
        return -1;
    };
    int const kelris = indexOf([](DungeonBossInfo const& b) { return b.entry == 4832; });
    int const akumai = indexOf([](DungeonBossInfo const& b) { return b.entry == 4829; });
    int const fires = indexOf([](DungeonBossInfo const& b) { return b.eventId == 5; });
    ASSERT_GE(kelris, 0);
    ASSERT_GE(fires, 0);
    EXPECT_LT(kelris, fires);
    EXPECT_EQ(fires + 1, akumai);
    // The walkway is cleared right before Old Serra'kis.
    int const walkway = indexOf([](DungeonBossInfo const& b) { return b.eventId == 9; });
    int const serrakis = indexOf([](DungeonBossInfo const& b) { return b.entry == 4830; });
    ASSERT_GE(walkway, 0);
    EXPECT_EQ(walkway + 1, serrakis);
    EXPECT_EQ(roster[walkway].encounterIndex, 5u);
    // No boss was removed or reordered, and only Old Serra'kis is optional.
    for (Row const& r : rows)
    {
        bool found = false;
        for (DungeonBossInfo const& b : roster)
            if (b.entry == r.entry && b.encounterIndex == r.bit && b.orderOverride < 0)
                found = b.optional == (r.entry == 4830) && !b.skipByDesign;
        EXPECT_TRUE(found) << r.name;
    }
    // The dive, surface and breath top-up events went with him.
    // The server's search leads out of the pool: no event for a fall into it.
    for (uint32 id : {3u, 4u, 7u, 8u})
        EXPECT_EQ(DungeonEventRegistry::Find(BFD, id), nullptr) << id;
}

TEST(DungeonEventBlackfathom, AnOptionalBossIsGivenUpAtTheSecondRise)
{
    using namespace DcOptionalBossRules;
    Attempt attempt;
    // No optional target: rises count for nothing
    EXPECT_EQ(OnLook(attempt, true), Lost::None);
    EXPECT_EQ(OnLook(attempt, false), Lost::None);
    EXPECT_EQ(OnLook(attempt, true), Lost::None);
    EXPECT_EQ(attempt.rises, 0u);

    // A rise that goes on when the target changes is not the new target's
    Aim(attempt, 4830);
    EXPECT_EQ(OnLook(attempt, true), Lost::None);
    EXPECT_EQ(attempt.rises, 0u);
    EXPECT_EQ(OnLook(attempt, false), Lost::None);

    // One rise, seen over many looks, is one; the same target keeps it
    for (int i = 0; i < 5; ++i)
    {
        Aim(attempt, 4830);
        EXPECT_EQ(OnLook(attempt, true), Lost::None);
    }
    EXPECT_EQ(OnLook(attempt, false), Lost::None);
    EXPECT_EQ(attempt.rises, 1u);
    EXPECT_EQ(OnLook(attempt, true), Lost::Air);

    // The next target starts anew
    Aim(attempt, 0);
    EXPECT_EQ(attempt.entry, 0u);
    EXPECT_EQ(attempt.rises, 0u);

    for (Lost const lost : {Lost::Wipe, Lost::Air, Lost::NoWay, Lost::Rez})
        EXPECT_EQ(std::string(RowWord(lost)).rfind("gave_up ", 0), 0u);
    EXPECT_EQ(RowWord(Lost::None), nullptr);

    // One length for the whole party: its dealers' rates add up, and a slow one hardly shortens the fight
    EXPECT_FLOAT_EQ(FightSeconds(std::array{12.0f, 12.0f, 12.0f}, 5.0f), 20.0f);
    EXPECT_FLOAT_EQ(FightSeconds(std::array{10.0f, 40.0f}, 4.0f), 32.0f);
    EXPECT_FLOAT_EQ(FightSeconds(std::array{12.0f}, 0.5f), 12.0f);
    EXPECT_FLOAT_EQ(FightSeconds({}, 5.0f), 0.0f);
}

TEST(DungeonEventBlackfathom, BuilderStampsPartyWideAndLastMovementOntoSteps)
{
    DungeonEvent ev = EventBuilder(1, 1, "x")
                          .Anchored(0)
                          .Persistent()
                          .PartyWide()
                          .MoveTo(0, 0, 0, 2)
                          .MoveTo(2, 0, 0, 1.5f)
                          .Jump(3, 0, 0, 1.5f)
                          .JumpSpeedZ(5.0f)
                          .UseGO(7, 10)
                          .SkipIfInstanceData(4, 3)
                          .Build();
    ASSERT_EQ(ev.steps.size(), 4u);
    EXPECT_TRUE(ev.partyWide);
    for (EventStep const& s : ev.steps)
        EXPECT_TRUE(s.partyWide);
    EXPECT_FALSE(ev.steps[0].lastMovementStep);
    EXPECT_FALSE(ev.steps[1].lastMovementStep);
    EXPECT_TRUE(ev.steps[2].lastMovementStep);
    EXPECT_FALSE(ev.steps[3].lastMovementStep);
    EXPECT_FLOAT_EQ(ev.steps[2].jumpSpeedZ, 5.0f);
    EXPECT_EQ(ev.steps[3].skipIfDataId, 4);
    EXPECT_EQ(ev.steps[3].skipIfDataValue, 3u);
    EXPECT_TRUE(IsOffMeshStepKind(EventStepKind::Jump));
    EXPECT_FALSE(IsOffMeshStepKind(EventStepKind::MoveTo));
    EXPECT_FALSE(IsMovementStepKind(EventStepKind::UseGameObject));
}
