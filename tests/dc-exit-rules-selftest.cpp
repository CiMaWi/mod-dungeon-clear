/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the rules for leaving the instance after a finished run
// (src/Ai/Dungeon/DungeonClear/Util/DcExitRules.h, dungeons WD3a): the way a member leaves by, the walk's deadline,
// what an overdue walk and a failed hearth do next, and the leave row's word. Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcExitRules.h"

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

bool Same(char const* a, char const* b) { return a && b && std::strcmp(a, b) == 0; }
}  // namespace

int main()
{
    using DcExitRules::Next;
    using DcExitRules::Way;
    float const longWalk = DcExitRules::kLongWalkYd;

    // The way: the stone only for a long walk or a route that does not reach the exit; without a stone, walk.
    Check(DcExitRules::Choose(true, true, longWalk + 1.0f) == Way::Hearth, "ready stone, long walk: hearth");
    Check(DcExitRules::Choose(true, true, longWalk) == Way::Walk, "ready stone, walk at the bound: walk");
    Check(DcExitRules::Choose(true, true, 40.0f) == Way::Walk, "ready stone, short walk: walk");
    Check(DcExitRules::Choose(true, false, 40.0f) == Way::Hearth, "ready stone, no route to the exit: hearth");
    Check(DcExitRules::Choose(false, true, longWalk * 4.0f) == Way::Walk, "no stone, long walk: walk");
    Check(DcExitRules::Choose(false, false, 0.0f) == Way::Walk, "no stone, no route: walk what there is");

    // The deadline: grows with the walk, never below the base, bounded for a nonsense length.
    Check(DcExitRules::WalkDeadlineMs(0.0f) == DcExitRules::kWalkBaseMs, "no walk: the base");
    Check(DcExitRules::WalkDeadlineMs(-5.0f) == DcExitRules::kWalkBaseMs, "negative walk: the base");
    Check(DcExitRules::WalkDeadlineMs(300.0f) > DcExitRules::WalkDeadlineMs(100.0f), "a longer walk waits longer");
    Check(DcExitRules::WalkDeadlineMs(300.0f) >= DcExitRules::kWalkBaseMs + 3u * 300u * 1000u / 7u - 300u,
          "about three times the run at 7 yd/s");
    Check(DcExitRules::WalkDeadlineMs(1e9f) == DcExitRules::WalkDeadlineMs(5000.0f), "bounded length");

    // An overdue walk: the stone when ready and tries are left, else give up (never a teleport).
    Check(DcExitRules::OnWalkOverdue(true, 0) == Next::Hearth, "overdue, ready stone: hearth");
    Check(DcExitRules::OnWalkOverdue(false, 0) == Next::GiveUp, "overdue, no stone: give up");
    Check(DcExitRules::OnWalkOverdue(true, DcExitRules::kMaxHearthTries) == Next::GiveUp,
          "overdue, tries spent: give up");

    // A failed hearth: try again while the stone is ready, then walk if a walk is still a way out.
    Check(DcExitRules::OnHearthFailed(true, 1, true, false) == Next::Hearth, "failed once, ready: hearth again");
    Check(DcExitRules::OnHearthFailed(true, DcExitRules::kMaxHearthTries, true, false) == Next::Walk,
          "tries spent, route: walk");
    Check(DcExitRules::OnHearthFailed(false, 1, true, false) == Next::Walk, "stone cooling, route: walk");
    Check(DcExitRules::OnHearthFailed(false, 1, false, false) == Next::GiveUp, "stone cooling, no route: give up");
    Check(DcExitRules::OnHearthFailed(false, 1, true, true) == Next::GiveUp,
          "the hearth was an overdue walk's fallback: give up");

    // The leave row's word.
    Check(Same(DcExitRules::LeaveWord(Way::Walk), "leave walk"), "walk word");
    Check(Same(DcExitRules::LeaveWord(Way::Hearth), "leave hearth"), "hearth word");
    Check(DcExitRules::LeaveWord(Way::None) == nullptr, "no way, no row");

    std::cout << "dc-exit-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
