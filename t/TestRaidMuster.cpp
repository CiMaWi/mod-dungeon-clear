/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"

#include "Ai/Dungeon/DungeonClear/DcRunState.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRaidMusterDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"

#include <cstdint>
#include <vector>

// The raid pre-boss muster phase machine (raid-support plan, Plan C):
// Idle -> Resting -> Rebuffing -> Ready, every phase timeout-bounded.

using DcRaidMusterDecision::Decide;
using DcRaidMusterDecision::Inputs;
using DcRaidMusterDecision::Phase;

namespace
{
    constexpr std::uint32_t GATHER = 120000;
    constexpr std::uint32_t REST = 35000;
    constexpr std::uint32_t REBUFF = 45000;

    // The authored defaults (DcSettingsRegistry). armed defaults to the phase's own stamp.
    Inputs In(bool staged, bool topped, bool rebuffDone, std::uint32_t now, std::uint32_t since,
              std::uint32_t armed = 0)
    {
        Inputs in;
        in.staged = staged;
        in.topped = topped;
        in.rebuffDone = rebuffDone;
        in.nowMs = now;
        in.phaseSinceMs = since;
        in.armedSinceMs = armed ? armed : since;
        in.gatherTimeoutMs = GATHER;
        in.restTimeoutMs = REST;
        in.rebuffTimeoutMs = REBUFF;
        return in;
    }
}

TEST(DcRaidMusterTest, IdleArmsIntoGatheringAndHolds)
{
    // Any stamps left over are not read.
    auto const v = Decide(Phase::Idle, In(false, false, false, 999999, 0));
    EXPECT_EQ(v.phase, Phase::Gathering);
    EXPECT_TRUE(v.hold);
    EXPECT_FALSE(v.beginRebuff);
}

TEST(DcRaidMusterTest, HoldsUntilStagedAndTopped)
{
    auto v = Decide(Phase::Gathering, In(true, false, false, 5000, 1000));
    EXPECT_EQ(v.phase, Phase::Resting);
    EXPECT_TRUE(v.hold);
    v = Decide(Phase::Gathering, In(false, true, false, 5000, 1000));
    EXPECT_EQ(v.phase, Phase::Gathering);
    EXPECT_TRUE(v.hold);
    v = Decide(Phase::Resting, In(true, true, false, 5000, 1000));
    EXPECT_EQ(v.phase, Phase::Rebuffing);
    EXPECT_TRUE(v.hold);
    EXPECT_TRUE(v.beginRebuff);
    EXPECT_FALSE(v.timedOut);
}

TEST(DcRaidMusterTest, AWaitForAMemberCostsNoRest)
{
    // 119 s on the way, longer than the rest may take: the rest has all its time from the arrival on.
    std::uint32_t const armed = 1000;
    EXPECT_EQ(Decide(Phase::Gathering, In(false, true, false, armed + 119000, armed)).phase, Phase::Gathering);
    auto v = Decide(Phase::Gathering, In(true, false, false, armed + 119000, armed));
    EXPECT_EQ(v.phase, Phase::Resting);
    EXPECT_FALSE(v.timedOut);
    std::uint32_t const here = armed + 119000;
    EXPECT_EQ(Decide(Phase::Resting, In(true, false, false, here + REST - 1, here, armed)).phase, Phase::Resting);
    v = Decide(Phase::Resting, In(true, false, false, here + REST, here, armed));
    EXPECT_EQ(v.phase, Phase::Rebuffing);
    EXPECT_TRUE(v.beginRebuff);
    EXPECT_TRUE(v.timedOut);
    // and the round its own after that
    std::uint32_t const buffing = here + REST;
    EXPECT_TRUE(Decide(Phase::Rebuffing, In(true, true, false, buffing + REBUFF - 1, buffing, armed)).hold);
}

TEST(DcRaidMusterTest, AMemberWhoLeavesTheRestIsWaitedForWithinTheSameBound)
{
    std::uint32_t const armed = 1000;
    EXPECT_EQ(Decide(Phase::Resting, In(false, true, false, 50000, 40000, armed)).phase, Phase::Gathering);
    EXPECT_EQ(Decide(Phase::Resting, In(false, true, false, armed + GATHER, 40000, armed)).phase, Phase::Rebuffing);
}

TEST(DcRaidMusterTest, AMemberWhoNeverComesEndsTheWaitAtItsBound)
{
    // The raid here has rested meanwhile: it buffs at once.
    auto v = Decide(Phase::Gathering, In(false, true, false, 1000 + GATHER, 1000));
    EXPECT_EQ(v.phase, Phase::Rebuffing);
    EXPECT_TRUE(v.beginRebuff);
    // One who is low is given the rest's own time, not more.
    v = Decide(Phase::Gathering, In(false, false, false, 1000 + GATHER, 1000));
    EXPECT_EQ(v.phase, Phase::Resting);
    v = Decide(Phase::Resting, In(false, false, false, 1000 + GATHER + REST, 1000 + GATHER, 1000));
    EXPECT_EQ(v.phase, Phase::Rebuffing);
    EXPECT_TRUE(v.timedOut);
}

TEST(DcRaidMusterTest, RebuffHoldsUntilDoneThenReleases)
{
    auto v = Decide(Phase::Rebuffing, In(true, true, false, 10000, 6000));
    EXPECT_EQ(v.phase, Phase::Rebuffing);
    EXPECT_TRUE(v.hold);
    // done, however long ago the muster began
    v = Decide(Phase::Rebuffing, In(true, true, true, 400000, 390000, 1000));
    EXPECT_EQ(v.phase, Phase::Ready);
    EXPECT_FALSE(v.hold);
    EXPECT_FALSE(v.timedOut);
    EXPECT_FALSE(v.cancelRebuff);
}

TEST(DcRaidMusterTest, RebuffTimesOutIntoReady)
{
    auto const v = Decide(Phase::Rebuffing, In(true, true, false, 6000 + REBUFF, 6000));
    EXPECT_EQ(v.phase, Phase::Ready);
    EXPECT_FALSE(v.hold);
    EXPECT_TRUE(v.timedOut);
    EXPECT_TRUE(v.cancelRebuff);
}

TEST(DcRaidMusterTest, ReadyStaysReleased)
{
    auto const v = Decide(Phase::Ready, In(false, false, false, 999999, 50000));
    EXPECT_EQ(v.phase, Phase::Ready);
    EXPECT_FALSE(v.hold);
    EXPECT_FALSE(v.cancelRebuff);
}

TEST(DcRaidMusterTest, ZeroTimeoutNeverExpires)
{
    Inputs in = In(false, false, false, 999999, 1);
    in.gatherTimeoutMs = in.restTimeoutMs = in.rebuffTimeoutMs = 0;
    EXPECT_EQ(Decide(Phase::Gathering, in).phase, Phase::Gathering);
    EXPECT_EQ(Decide(Phase::Rebuffing, in).phase, Phase::Rebuffing);
    in.staged = true;
    EXPECT_EQ(Decide(Phase::Resting, in).phase, Phase::Resting);
}

TEST(DcRaidMusterTest, TheReleaseNamesWhatWasShort)
{
    using DcRaidMusterDecision::ReleaseWord;
    EXPECT_STREQ(ReleaseWord(true, false, false), "mustered");
    EXPECT_STREQ(ReleaseWord(true, true, false), "mustered short rest");
    EXPECT_STREQ(ReleaseWord(true, true, true), "mustered short rebuff");
    EXPECT_STREQ(ReleaseWord(false, true, true), "mustered short missing");
}

// --- THE BUDGET ONLY EXISTS WHERE THE KERNEL IS ASKED -----------------------
//
// Every bound here is `now - since >= budget`, evaluated on the tick the glue
// calls Decide. That makes the CALL SITE part of the contract, and it is the
// half that was wrong live: the muster was hosted only in
// DungeonClearEngageBossAction, behind DungeonClearAtBossTrigger, whose last
// gate was DcPartyState::IsBetweenPullsReady — a gate the muster itself made
// unsatisfiable by pushing RestHealthPct/RestManaPct to 100 (IsPartyReady is
// strict on every healer, and the priest single-target buffing the raid is a
// healer who is never at full mana). Vaelastrasz, 2026-08-28: the kernel was
// asked three times in 126s against a 60s ceiling, and four sibling raids stood
// there 77s, 89s, 116s and 218s.
//
// These two tests pin both halves: sparse sampling releases late no matter how
// correct the kernel is, and per-tick sampling releases on the budget. The fix
// is the call site (DungeonClearAtBossTrigger ticks DcRaidMuster::Holds every
// tick and gates on its verdict); this is the statement of why it has to.
namespace
{
    // Drive the machine from Idle over a list of evaluation offsets (ms from
    // the arming tick), with a raid that never comes staged/topped and buffs
    // that never finish. Returns how long after arming the tick that first read
    // Ready happened. Offsets are taken from a non-zero epoch because
    // Expired() treats a zero stamp as "unset".
    std::uint32_t ReleaseDelayOverSamples(std::vector<std::uint32_t> const& offsetsMs)
    {
        constexpr std::uint32_t kEpoch = 1000;
        Phase phase = Phase::Idle;
        std::uint32_t phaseSince = 0;
        std::uint32_t armed = 0;
        for (std::uint32_t off : offsetsMs)
        {
            std::uint32_t const now = kEpoch + off;
            Inputs in = In(false, false, false, now, phaseSince);
            in.armedSinceMs = armed;
            auto const v = Decide(phase, in);
            if (v.phase != phase)
            {
                phase = v.phase;
                phaseSince = now;
                if (phase == Phase::Gathering)
                    armed = now;   // as the glue does on the arming tick
            }
            if (phase == Phase::Ready)
                return now - armed;
        }
        return 0;
    }
}

TEST(DcRaidMusterTest, SparseSamplingReleasesLongPastTheBounds)
{
    // Asked three times a minute apart after the arrivals' time, the raid stands there far longer than its bounds.
    EXPECT_EQ(ReleaseDelayOverSamples({0, 179000, 299000, 419000}), 419000u);
}

TEST(DcRaidMusterTest, PerTickSamplingReleasesOnTheBounds)
{
    std::vector<std::uint32_t> ticks;
    for (std::uint32_t t = 0; t <= 300000; t += 100)
        ticks.push_back(t);
    // Nobody comes, eats or buffs: each phase ends at its own bound.
    EXPECT_EQ(ReleaseDelayOverSamples(ticks), GATHER + REST + REBUFF);
}

// ---- after a wipe (PvE development WPE41) ------------------------------------------

TEST(DcRaidMusterTest, AfterAWipeTheSameBossGetsAFreshMuster)
{
    DcRunState run;
    run.ArmMuster(12118);
    run.musterPhase = static_cast<std::uint8_t>(Phase::Ready);
    run.musterPhaseSinceMs = 5000;
    run.musterArmedMs = 1000;
    run.musterRebuffIssuedMs = 4000;
    // Left as it was, the second try pulls at once.
    EXPECT_FALSE(Decide(static_cast<Phase>(run.musterPhase), In(false, false, false, 900000, 5000)).hold);

    run.ArmMuster(0);
    EXPECT_NE(run.musterBossEntry, 12118u);  // the muster's own test for another boss arms it anew
    EXPECT_EQ(run.musterArmedMs, 0u);
    EXPECT_EQ(run.musterRebuffIssuedMs, 0u);
    auto const v = Decide(static_cast<Phase>(run.musterPhase), In(false, false, false, 900000, run.musterPhaseSinceMs));
    EXPECT_EQ(v.phase, Phase::Gathering);
    EXPECT_TRUE(v.hold);
}

TEST(DcRaidMusterTest, AMemberThatNeverComesHoldsTheRaidToTheBoundOnly)
{
    using DcWipeRules::Hold;
    using DcWipeRules::RaidHoldStep;
    constexpr std::uint32_t wipe = 1000;
    constexpr std::uint32_t bound = 600000;
    constexpr std::uint32_t wait = 30000;
    // 39 of 40 are back after four minutes; the last one never comes. The muster is not asked before the retry.
    for (std::uint32_t now = wipe; now < wipe + bound; now += 1000)
        ASSERT_EQ(RaidHoldStep(false, now < 241000 ? 0 : 39, 40, 0, wipe, now, wait, bound), Hold::Wait);
    EXPECT_EQ(RaidHoldStep(false, 39, 40, 0, wipe, wipe + bound, wait, bound), Hold::Retry);
    EXPECT_EQ(RaidHoldStep(false, 36, 40, 0, wipe, wipe + bound, wait, bound), Hold::Retry);
    EXPECT_EQ(RaidHoldStep(false, 35, 40, 0, wipe, wipe + bound, wait, bound), Hold::End);

    // Then the 39 muster like any raid: it asks only for those that are here.
    auto const v = Decide(Phase::Rebuffing, In(true, true, true, wipe + bound + 60000, wipe + bound + 40000));
    EXPECT_EQ(v.phase, Phase::Ready);
    EXPECT_FALSE(v.hold);
}

// Landing matrix of 2026-12-29: the opener reached a large boss from 42.5yd, his gate stands at 38.5yd, and the raid
// fought without its muster.
TEST(DcRaidMusterTest, ReleasedOnlyForItsBossAndUntilTheNextFight)
{
    using DcRaidMusterDecision::Released;
    constexpr std::uint32_t BOSS = 11982;
    EXPECT_FALSE(Released(static_cast<std::uint8_t>(Phase::Idle), false, 0, BOSS));
    EXPECT_FALSE(Released(static_cast<std::uint8_t>(Phase::Rebuffing), false, BOSS, BOSS));
    EXPECT_TRUE(Released(static_cast<std::uint8_t>(Phase::Ready), false, BOSS, BOSS));
    EXPECT_FALSE(Released(static_cast<std::uint8_t>(Phase::Ready), true, BOSS, BOSS));
    EXPECT_FALSE(Released(static_cast<std::uint8_t>(Phase::Ready), false, 12118, BOSS));
}

// WPE58: the leader leaves the trap beside his stand while the raid still musters, and is at the boss all the same.
TEST(DcRaidMusterTest, StandsFromItsBeginUntilTheFight)
{
    using DcRaidMusterDecision::Stands;
    constexpr std::uint32_t BOSS = 12018;
    EXPECT_FALSE(Stands(static_cast<std::uint8_t>(Phase::Idle), false, BOSS, BOSS));
    EXPECT_TRUE(Stands(static_cast<std::uint8_t>(Phase::Gathering), false, BOSS, BOSS));
    EXPECT_TRUE(Stands(static_cast<std::uint8_t>(Phase::Ready), false, BOSS, BOSS));
    EXPECT_FALSE(Stands(static_cast<std::uint8_t>(Phase::Ready), true, BOSS, BOSS));
    EXPECT_FALSE(Stands(static_cast<std::uint8_t>(Phase::Gathering), false, 11988, BOSS));
}
