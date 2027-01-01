/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of the rules for leaving the instance after a finished run
// (src/Ai/Dungeon/DungeonClear/Util/DcExitRules.h, dungeons WD3a; the finder's way, WD6c): the way a member leaves
// by, the finder's way first for a member it brought in, the walk's deadline,
// what an overdue walk and a failed hearth do next, the leave row's word, and the glide's rejoin watch
// (Util/DcProgressWatchdog.h, the WD3 review fix). Run by the hub's
// `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcExitRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcProgressWatchdog.h"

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

    // The finder's way: first for a member of a finder group, for its tries; then the walk or the stone decide.
    Check(DcExitRules::TakesFinder(true, 0), "finder group, no try yet: the finder");
    Check(DcExitRules::TakesFinder(true, DcExitRules::kMaxFinderTries - 1), "finder group, a try left: the finder");
    Check(!DcExitRules::TakesFinder(true, DcExitRules::kMaxFinderTries), "finder group, tries spent: walk or stone");
    Check(!DcExitRules::TakesFinder(false, 0), "a party that came in by the entrance: never the finder");
    Check(DcExitRules::kMaxFinderTries >= 1 && DcExitRules::kFinderWaitMs > 0, "the finder is tried, and waited for");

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

    // A busy member (a cast, the global cooldown) waits for the stone without spending a try, for a bounded time.
    Check(DcExitRules::WaitsForStone(true, 0), "busy, just found: wait");
    Check(DcExitRules::WaitsForStone(true, DcExitRules::kHearthBusyWaitMs - 1), "busy inside the bound: wait");
    Check(!DcExitRules::WaitsForStone(true, DcExitRules::kHearthBusyWaitMs), "busy past the bound: a counted try");
    Check(!DcExitRules::WaitsForStone(false, 0), "not busy: the try is made");

    // The glide's rejoin watch: a walk back to the route that comes no nearer to its point for the window is lost.
    {
        DcProgressWatchdog w;
        Check(w.TickRejoin(166, 10.0f, 0.5f, 1000, 6000), "first rejoin tick arms the watch");
        Check(w.TickRejoin(166, 9.8f, 0.5f, 6900, 6000), "inside the window without progress: still rejoining");
        Check(!w.TickRejoin(166, 9.8f, 0.5f, 7000, 6000), "no nearer for the window: lost");
        Check(!w.TickRejoin(166, 9.6f, 0.5f, 9000, 6000), "less than minClose nearer is no progress");
        Check(w.TickRejoin(166, 9.0f, 0.5f, 9100, 6000), "nearer by minClose: progress");
        Check(w.TickRejoin(166, 9.0f, 0.5f, 15000, 6000), "the window counts from the last progress");
        Check(!w.TickRejoin(166, 9.0f, 0.5f, 15100, 6000), "and ends 6 s after it");
        Check(w.TickRejoin(167, 12.0f, 0.5f, 15200, 6000), "a new route point starts a new watch");
        w.EndRejoin();
        Check(w.TickRejoin(167, 12.0f, 0.5f, 30000, 6000), "back on the line: the next rejoin starts fresh");
        DcProgressWatchdog x;
        x.TickRejoin(5, 8.0f, 0.5f, 0xFFFFF000u, 6000);
        Check(x.TickRejoin(5, 8.0f, 0.5f, 0x00000100u, 6000), "across the clock's wrap: inside the window");
        Check(!x.TickRejoin(5, 8.0f, 0.5f, 0x00001800u, 6000), "across the clock's wrap: lost after the window");
    }

    // A leaving member held in a fight (dungeons DN20): let go once nobody has struck it for the bound.
    {
        using DcExitRules::Held;
        using DcExitRules::kHeldMs;
        using DcExitRules::LetsGo;
        Held h;
        Check(!LetsGo(h, false, false, 100, 1000), "held: no fight, nothing to let go");
        Check(!LetsGo(h, true, false, 100, 2000), "held: a fight just begun");
        Check(!LetsGo(h, true, false, 100, 2000 + kHeldMs - 1), "held: inside the bound");
        Check(LetsGo(h, true, false, 100, 2000 + kHeldMs), "held: nobody struck it for the bound");
        h.letGo = true;
        Check(!LetsGo(h, false, false, 100, 8000), "held: free after it let go");
        Check(LetsGo(h, true, false, 100, 8100), "held: the fight back without a blow is let go at once");
        Check(!LetsGo(h, true, true, 100, 8200), "held: an attacker in reach");
        Check(!LetsGo(h, true, false, 100, 8300), "held: the bound counts anew from the blow");
        Check(!LetsGo(h, true, false, 90, 8200 + kHeldMs), "held: struck from afar, health falls");
        Check(LetsGo(h, true, false, 95, 8200 + 2 * kHeldMs), "held: health that rises is no blow");
        Held w;
        Check(!LetsGo(w, true, false, 100, 0xFFFFFF00u), "held: across the clock's wrap, begun");
        Check(LetsGo(w, true, false, 100, 0xFFFFFF00u + kHeldMs), "held: across the clock's wrap, let go");
    }

    // The leave row's word.
    Check(Same(DcExitRules::LeaveWord(Way::Walk), "leave walk"), "walk word");
    Check(Same(DcExitRules::LeaveWord(Way::Hearth), "leave hearth"), "hearth word");
    Check(Same(DcExitRules::LeaveWord(Way::Finder), "leave finder"), "finder word");
    Check(DcExitRules::LeaveWord(Way::None) == nullptr, "no way, no row");

    std::cout << "dc-exit-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
