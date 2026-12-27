/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Checks the walk-hold rules (src/Ai/Dungeon/DungeonClear/Util/DcWalkHoldRules.h, dungeons WJ29b): when the
// driver ends a walk of the leader that the movement layer leads round creatures, and how long the target given up is
// set aside. Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <cstdint>
#include <functional>
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcWalkHoldRules.h"

namespace
{
using namespace DcWalkHoldRules;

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

constexpr float RUN = 7.0f;  // yards a second

struct End
{
    Verdict verdict = Verdict::Walk;
    float walked = 0.0f;
};

// Walks along x for `seconds`, looking every half second; restAt gives the rest of the way after so many yards
End Go(float seconds, std::function<float(float)> const& restAt, uint32_t startMs = 1000, float straight = 0.0f)
{
    Walk walk;
    End end;
    for (float s = 0.0f; s <= seconds && end.verdict == Verdict::Walk; s += 0.5f)
    {
        end.walked = s * RUN;
        end.verdict =
            Observe(walk, {5, end.walked, 0.0f, restAt(end.walked), straight,
                           startMs + static_cast<uint32_t>(s * 1000)});
    }
    return end;
}

void CaseWalk()
{
    Check(Go(9.0f, [](float w) { return 60.0f - w; }).verdict == Verdict::Walk, "a straight walk was ended");
    // Out 15 yards, then on: the whole way is 90 for 60
    Check(Go(12.0f, [](float w) { return w < 15.0f ? 60.0f + w : 90.0f - w; }).verdict == Verdict::Walk,
          "a sensible way round was ended");
    // The corridor back the way it came: 207 yards for 57
    End const back = Go(30.0f, [](float w) { return 57.0f + w; });
    Check(back.verdict == Verdict::Grows && back.walked > kReachYd && back.walked < kReachYd + RUN,
          "a walk back was not ended after a pack's reach");
    // Sideways, the rest never longer: ended once walked and rest pass twice the way
    End const round = Go(30.0f, [](float) { return 50.0f; });
    Check(round.verdict == Verdict::Round && round.walked > 50.0f && round.walked < 50.0f + RUN,
          "a way round of more than twice the way was not ended");
    // A target 5 yards off: a step round it is no way round
    Check(Go(2.0f, [](float) { return 5.0f; }).verdict == Verdict::Walk, "a step round a near target was ended");
}

void CaseUnknown()
{
    Check(Go(30.0f, [](float) { return -1.0f; }).verdict == Verdict::Walk, "a walk without a known way was judged");
    // The way is lost after the begin: the straight line still tells
    Walk walk;
    Observe(walk, {5, 0.0f, 0.0f, 50.0f, 40.0f, 1000});
    Check(Observe(walk, {5, 3.0f, 0.0f, -1.0f, 40.0f, 1500}) == Verdict::Walk, "a lost way ended the walk");
    Check(Observe(walk, {5, 6.0f, 0.0f, -1.0f, 80.0f, 2000}) == Verdict::Grows, "the straight line was not used");
}

void CaseBegin()
{
    Walk walk;
    Observe(walk, {5, 0.0f, 0.0f, 50.0f, 0.0f, 1000});
    Check(!Due(walk, 5, 1499) && Due(walk, 5, 1500) && Due(walk, 6, 1001) && Due(Walk{}, 5, 0),
          "a look is due at the wrong time");
    Check(Observe(walk, {6, 0.0f, 0.0f, 90.0f, 0.0f, 1500}) == Verdict::Walk, "another goal kept the old begin");
    // The layer hands the bot back and takes it again a second later: the same walk
    Check(Observe(walk, {6, 0.0f, 0.0f, 111.0f, 0.0f, 2500}) == Verdict::Grows, "a short gap began a new walk");
    Check(Observe(walk, {6, 0.0f, 0.0f, 140.0f, 0.0f, 2501 + kGapMs}) == Verdict::Walk,
          "a long gap did not begin a new walk");
    // The leader's looks come 2 to 3 s apart while it is led: back and forth, 35 yd farther from its goal than before
    Walk slow;
    Observe(slow, {7, 0.0f, 0.0f, 173.0f, 0.0f, 1000});
    Check(Observe(slow, {7, 12.0f, 0.0f, 192.0f, 0.0f, 4000}) == Verdict::Walk, "a way still in bounds was ended");
    Check(Observe(slow, {7, 24.0f, 0.0f, 206.0f, 0.0f, 7000}) == Verdict::Grows, "looks 3 s apart began new walks");
    Walk wrap;
    Observe(wrap, {5, 0.0f, 0.0f, 50.0f, 0.0f, 0xFFFFFF00u});
    Check(Observe(wrap, {5, 0.0f, 0.0f, 75.0f, 0.0f, 0x100u}) == Verdict::Grows, "the clock's wrap began a new walk");
}

void CaseAside()
{
    Asides asides;
    Check(!asides.Has(1, 0.0f, 0.0f, 1000), "an empty list has a target");
    asides.Add(1, 0.0f, 0.0f, 1000);
    Check(asides.Has(1, 5.0f, 5.0f, 2000) && !asides.Has(2, 5.0f, 5.0f, 2000), "the wrong target is set aside");
    Check(!asides.Has(1, kAsideYd + 1.0f, 0.0f, 2000), "a leader that moved on may not choose it");
    Check(!asides.Has(1, 0.0f, 0.0f, 1000 + kAsideMs), "it is set aside past its time");
    asides.Add(1, 40.0f, 0.0f, 3000);
    Check(asides.list.size() == 1 && asides.Has(1, 40.0f, 0.0f, 3000), "given up again it is kept twice");
    asides.Add(2, 40.0f, 0.0f, 3500);
    Check(asides.Has(1, 40.0f, 0.0f, 3500) && asides.Has(2, 40.0f, 0.0f, 3500), "a second target pushed the first out");
    asides.PullBegan();
    Check(!asides.Has(1, 40.0f, 0.0f, 3500) && !asides.Has(2, 40.0f, 0.0f, 3500), "another pull did not end it");
}
}  // namespace

int main()
{
    CaseWalk();
    CaseUnknown();
    CaseBegin();
    CaseAside();
    std::cout << "dc-walk-hold-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
