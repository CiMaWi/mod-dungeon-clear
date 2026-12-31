/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of how long a bot's within-tick memo holds (src/Ai/Dungeon/DungeonClear/Util/DcTickMemo.h, dungeons-5
// DN17): one step of the server, however long it takes. Before, answers were dropped 50 ms after the first one, so a
// slow step searched the way to the same creature once per group member.
// Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcTickMemo.h"

namespace
{
int passed = 0;
int failed = 0;

void Check(bool ok, std::string const& what)
{
    if (ok)
        ++passed;
    else
    {
        ++failed;
        std::cout << "FAIL: " << what << "\n";
    }
}

// Five members held by the same eight creatures on another floor, each search 10 ms: how many searches one step pays.
int Searches(DcTickMemo& memo, std::uint64_t step)
{
    int searches = 0;
    for (int member = 0; member < 5; ++member)
        for (std::uint64_t guid = 1; guid <= 8; ++guid)
        {
            // The step's time stands still while its searches run
            memo.EnsureFresh(step);
            bool known = false;
            for (std::uint8_t i = 0; i < memo.levelReachableCount; ++i)
                known = known || memo.levelReachable[i].guid == guid;
            if (known)
                continue;
            ++searches;
            memo.levelReachable[memo.levelReachableCount++] = {guid, 0};
        }
    return searches;
}
}  // namespace

int main()
{
    DcTickMemo memo;
    Check(Searches(memo, 1000) == 8, "each creature is searched once in a step");
    Check(memo.levelReachableCount == 8, "the step's answers are kept to its end");
    Check(Searches(memo, 1001) == 8, "the next step asks again, also one ms later");

    memo.partyCombatFlag = 1;
    memo.scriptedStage = 3;
    memo.EnsureFresh(1001);
    Check(memo.partyCombatFlag == 1 && memo.scriptedStage == 3, "another asker of the step finds the answers");
    memo.EnsureFresh(1002);
    Check(memo.partyCombatFlag == -1 && memo.scriptedStage == -2 && memo.levelReachableCount == 0,
          "a new step finds none");

    DcTickMemo early;
    early.EnsureFresh(0);
    early.atBossEngage = 1;
    early.EnsureFresh(0);
    Check(early.atBossEngage == -1, "nothing is kept before the first world update");

    std::cout << "dc-tick-memo: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
