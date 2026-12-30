// The boss stage owns the walk only while it can walk or strike (dungeons-5 DN3).

#include <cstdint>
#include <cstdio>

#include "Ai/Dungeon/DungeonClear/Util/DcBossWalkRules.h"

using namespace DcBossWalkRules;

namespace
{
    constexpr uint32_t kGrace = 3000;

    int passed = 0;
    int failed = 0;

    void Check(bool ok, char const* what)
    {
        if (ok)
            ++passed;
        else
        {
            ++failed;
            std::printf("FAIL: %s\n", what);
        }
    }

    // A leader that comes near a boss behind a wall: the stage's direct walk goes nowhere, the long route (20 s) ends
    // beside him. One tick is 500 ms. Returns the ms until he stands beside the boss, 0 when he never does.
    struct Run
    {
        bool directWorks = false;
        uint32_t sightFromMs = 0;  // so long on the route he sees the boss, and the direct walk works; 0: never
        int turns = 0;             // times the walk changed its owner
        uint32_t reachedMs = 0;
    };

    void Drive(Run& run)
    {
        State state;
        uint32_t refusedSince = 0;
        uint32_t routeMs = 0;
        uint32_t directMs = 0;
        bool stageOwned = true;
        for (uint32_t now = 1000; now < 600000; now += 500)
        {
            bool const sees = run.sightFromMs && routeMs >= run.sightFromMs;
            bool const beside = routeMs >= 20000 || directMs >= 2000;
            if (beside)
            {
                run.reachedMs = now;
                return;
            }
            bool const owns = Owns(state, {7, sees, beside});
            run.turns += owns != stageOwned;
            stageOwned = owns;
            if (!owns)
            {
                routeMs += 500;
                continue;
            }
            if (run.directWorks || sees)
            {
                directMs += 500;
                refusedSince = 0;
                continue;
            }
            if (!refusedSince)
                refusedSince = now;
            if (GivesBack(true, false, sees, refusedSince, now, kGrace))
                state.boss = 7;
        }
    }
}

int main()
{
    // The hand-over
    Check(GivesBack(true, false, false, 1000, 4000, kGrace), "refused for the grace, no sight: given back");
    Check(!GivesBack(false, false, false, 1000, 9000, kGrace), "it can walk: kept");
    Check(!GivesBack(true, true, false, 1000, 9000, kGrace), "it is walking: kept");
    Check(!GivesBack(true, false, true, 1000, 9000, kGrace), "it can strike from afar: kept");
    Check(!GivesBack(true, false, false, 1000, 3999, kGrace), "refused for less than the grace: kept");
    Check(!GivesBack(true, false, false, 0, 9000, kGrace), "no refusal noted: kept");
    Check(GivesBack(true, false, false, 0xFFFFFF00u, 3000, kGrace), "the clock wrapped in between");

    // Until when
    State state;
    Check(Owns(state, {7, false, false}), "nothing given back: the stage's");
    state.boss = 7;
    Check(!Owns(state, {7, false, false}), "given back: the route's");
    Check(!Owns(state, {7, false, false}), "and it stays the route's, whatever time passes");
    Check(Owns(state, {7, true, false}) && state.boss == 0, "a strike possible: the stage's again");
    state.boss = 7;
    Check(Owns(state, {7, false, true}) && state.boss == 0, "beside the boss: the stage's again");
    state.boss = 7;
    Check(Owns(state, {8, false, false}) && state.boss == 0, "another boss: the stage's");
    Check(!IsGivenBack(State{}, 0), "no boss is never given back");

    // The whole walk
    Run wall;
    Drive(wall);
    Check(wall.reachedMs != 0, "a wall between: the long route brings him to the boss");
    Check(wall.turns <= 1, "a wall between: the walk changes its owner once");
    Run corner;
    corner.sightFromMs = 5000;
    Drive(corner);
    Check(corner.reachedMs != 0 && corner.turns == 2, "sight on the way: the stage takes him there");
    Run open;
    open.directWorks = true;
    Drive(open);
    Check(open.reachedMs != 0 && open.turns == 0, "nothing between: the walk never changes its owner");

    std::printf("dc-boss-walk-rules: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
