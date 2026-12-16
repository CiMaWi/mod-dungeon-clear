/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of who takes a keeper's torch (src/Ai/Dungeon/DungeonClear/Util/DcTorchLooterRules.h, dungeons
// WD32-ii): only a member with room loots, the leader first; between fights the nearest member with room walks to the
// corpse; in a fight nobody is walked; when no living member has room the step ends (a stall), never a retry. Run by
// the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcTorchLooterRules.h"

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

using DcTorchLooterRules::Act;
using DcTorchLooterRules::Choose;
using DcTorchLooterRules::Member;

bool Is(DcTorchLooterRules::Choice const& c, Act act, int member) { return c.act == act && c.member == member; }
}  // namespace

int main()
{
    // Member: atCorpse, hasRoom, isLeader, distance to the corpse.
    Member const leaderAtFull{true, false, true, 2.0f};
    Member const leaderAtRoom{true, true, true, 2.0f};
    Member const leaderFarRoom{false, true, true, 30.0f};
    Member const leaderFarFull{false, false, true, 30.0f};
    Member const atFull{true, false, false, 3.0f};
    Member const atRoom{true, true, false, 3.0f};
    Member const nearRoom{false, true, false, 8.0f};
    Member const farRoom{false, true, false, 25.0f};
    Member const farFull{false, false, false, 12.0f};

    // The run-1 fault: the leader stands at the corpse with full bags; a member with room loots instead.
    Check(Is(Choose({leaderAtFull, atRoom}, true), Act::Loot, 1), "a full leader at the corpse: the member with room");
    Check(Is(Choose({leaderAtFull, nearRoom, farRoom}, true), Act::Walk, 1),
          "a full leader, nobody with room at the corpse: the nearest member with room walks there");
    Check(Is(Choose({leaderAtFull, farRoom, nearRoom}, true), Act::Walk, 2), "the nearest, whatever the order");
    // In a fight nobody is walked; the corpse waits for a member with room standing there (or the step between fights).
    Check(Is(Choose({leaderAtFull, atFull, nearRoom}, false), Act::Wait, -1),
          "in a fight, nobody with room at the corpse: wait, no loot attempt");
    Check(Is(Choose({leaderAtFull, atRoom}, false), Act::Loot, 1),
          "in a fight, a member with room at the corpse loots");
    // The leader is preferred among those with room at the corpse.
    Check(Is(Choose({atRoom, leaderAtRoom}, true), Act::Loot, 1), "the leader with room at the corpse loots first");
    Check(Is(Choose({leaderFarRoom, atRoom}, true), Act::Loot, 1), "a member with room already there before a walk");
    Check(Is(Choose({leaderFarRoom, farFull}, true), Act::Walk, 0), "only the leader has room: it walks");
    // The end: nobody alive has room. Never a loot attempt, never a walk; the step ends.
    Check(Is(Choose({leaderAtFull, atFull, farFull}, true), Act::NoRoom, -1), "nobody has room: the step ends");
    Check(Is(Choose({leaderFarFull, farFull}, false), Act::NoRoom, -1),
          "nobody has room in a fight: the step ends too");
    Check(Is(Choose({}, true), Act::NoRoom, -1), "no living member: the step ends");
    // A loot is never chosen for a member without room (the spin of run 2: 28870 attempts in two minutes).
    bool neverFull = true;
    std::vector<Member> const pool{leaderAtFull, atFull, atRoom, nearRoom, farFull, leaderFarRoom};
    for (Member const& a : pool)
        for (Member const& b : pool)
            for (bool walk : {true, false})
            {
                DcTorchLooterRules::Choice const c = Choose({a, b}, walk);
                std::vector<Member> const two{a, b};
                if ((c.act == Act::Loot || c.act == Act::Walk) && !two[c.member].hasRoom)
                    neverFull = false;
                if (c.act == Act::Loot && !two[c.member].atCorpse)
                    neverFull = false;
            }
    Check(neverFull, "no loot or walk for a member without room, no loot away from the corpse");

    std::cout << "dc-torch-looter-rules: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
