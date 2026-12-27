/*
 * mod-dungeon-clear -- the rule headers' timers across getMSTime()'s step back to 0 (after 49.7 days).
 */

#include <cstdio>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Data/ScriptedPullRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcHorEscapeDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPosGauntletDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearMath.h"

namespace
{
int passed = 0;
int failed = 0;

void Check(bool ok, char const* what)
{
    ok ? ++passed : ++failed;
    if (!ok)
        std::printf("FAIL %s\n", what);
}

// A stamp 500 ms before the step, and the clock 2000 ms after it: 2501 ms apart
constexpr std::uint32_t THEN = 0xFFFFFFFFu - 500;
constexpr std::uint32_t NOW = 2000;

void TestPull()
{
    using namespace DungeonClearMath;

    Check(ScriptedPullEngageStalled(THEN - DC_SCRIPTED_PULL_ENGAGE_STALL_MS, NOW), "a stalled camp fight is seen");
    Check(ScriptedPullStandoffStalled(THEN - DC_SCRIPTED_PULL_STANDOFF_MS, NOW), "a stand-off is seen");
    Check(!ScriptedPullStandoffStalled(NOW + 5, NOW), "a stamp ahead of the clock is no stall");

    std::uint32_t since = THEN;
    Check(ShouldBreakStuckCombat(true, NOW, 1000, since), "a stuck combat flag times out");
    since = THEN;
    Check(MayDriveWhileFlagged(true, false, NOW, 1000, since), "the grace of a flag runs out");
    since = THEN;
    float best = 10.0f;
    Check(!ShouldKeepAvoidDetour(NOW, 10.0f, 1000, 1.0f, since, best), "a detour without progress ends");
    since = THEN;
    Check(DecideChase(10.0f, 5.0f, 10.0f, true, 5.0f, NOW, 1000, since) == ChaseVerdict::GiveUp,
          "a chase held too long is given up");

    DcRoomClearRules::RoomClearClock clock;
    clock.lastRemaining = 3;
    clock.lastTickMs = 0xFFFFFFFFu - 100;
    DcRoomClearRules::RoomClearGiveUpDue(clock, 3, true, false, 100, 60000);
    Check(clock.idleMs == 201, "a room's idle time counts the tick across the step");
}

void TestRez()
{
    using namespace DcRezDecision;

    Member dead;
    dead.isDead = true;
    Member alive;
    std::vector<Member> const members{dead, alive};

    Inputs in;
    in.nowMs = NOW;
    in.rezBlocked = true;
    in.blockedSinceMs = THEN;
    in.blockedHoldMaxMs = 1000;
    Check(Decide(in, members).reason == Reason::BlockedStandDown, "a block that outlives its hold is left");

    Inputs none;
    none.nowMs = NOW;
    none.partyEngaged = true;
    none.noRezzerSinceMs = THEN;
    none.noRezzerHoldMaxMs = 1000;
    Check(Decide(none, members).outcome == Outcome::Disable, "the hold without a rezzer has its ceiling");

    Inputs quiet;
    quiet.nowMs = NOW;
    quiet.noRezzerQuietSinceMs = THEN;
    quiet.noRezzerQuietGraceMs = 1000;
    Check(Decide(quiet, members).outcome == Outcome::Disable, "quiet long enough counts");
}

void TestEscape()
{
    using namespace DcHorEscape;

    Inputs in;
    in.active = true;
    in.leaderAlive = true;
    in.leaderStop = 1;
    in.stallStop = 1;
    in.distToStand = 100.0f;
    in.addsAlive = 2;
    in.nowMs = NOW;
    in.targetStopSinceMs = THEN;
    in.grabThreatMs = 1000;
    Check(Decide(in).state != State::Threat, "the pickup of loose adds ends after its bound");

    in.lkToLeaderDist = 1.0f;
    in.stallDist = 5.0f;
    in.stallMs = 1000;
    in.stopHoldSinceMs = THEN;
    Check(Decide(in).reportStall, "a stop held too long is reported");

    Inputs idle;
    idle.active = true;
    idle.leaderAlive = true;
    idle.leaderStop = 1;
    idle.stallStop = 1;
    idle.standLeash = 5.0f;
    idle.addsAlive = 1;
    idle.looseAddDist = 10.0f;
    idle.engageReach = 20.0f;
    idle.engageMelee = 5.0f;
    idle.engageIdleMs = 1000;
    idle.idleSinceMs = THEN;
    idle.nowMs = NOW;
    Check(Decide(idle).state == State::Engage, "an idle tank walks to the loose add");
}

void TestGauntlet()
{
    using namespace DcPosGauntlet;

    Inputs in;
    in.bossesDone = true;
    in.progress = 3;
    in.phase = PhaseOf(in.progress);
    in.nowMs = NOW;
    in.phaseSinceMs = THEN;
    in.waveGraceMs = 1000;
    Check(Decide(in).state == State::Gate2, "the grace for a wave runs out");

    in.waveAlive = 1;
    in.nearestWaveDist = 1.0f;
    in.waveEngageRange = 10.0f;
    in.waveArmedLatched = true;
    in.waveHoldSinceMs = THEN;
    in.waveStandoffMs = 1000;
    Check(Decide(in).pullWave, "a silent wave is pulled after its standoff");

    Inputs gate;
    gate.bossesDone = true;
    gate.progress = 2;
    gate.rpInPlace = true;
    gate.phase = PhaseOf(gate.progress);
    gate.gateLeash = 1.0f;
    gate.nowMs = NOW;
    gate.phaseSinceMs = THEN;
    gate.gateHoldSinceMs = THEN;
    gate.gateStallMs = 1000;
    Check(Decide(gate).stalled, "a gate that stays shut stalls");
}
}

int main()
{
    TestPull();
    TestRez();
    TestEscape();
    TestGauntlet();
    std::printf("dc-clock-wrap: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
