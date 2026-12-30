// A failed pull is remembered by its pack (dungeons-5 DN12).

#include <cstdint>
#include <cstdio>
#include <map>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcPullMemoryRules.h"

using namespace DcPullMemoryRules;

namespace
{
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
}

int main()
{
    std::map<uint64_t, Seen> world{{1, {true, false}}, {2, {true, false}}, {3, {true, false}}};
    auto const read = [&world](uint64_t const guid) { return world[guid]; };
    std::vector<Pack> packs;

    // Two members in turn: the first pull of member 1 fails, the sibling must not be pulled next
    Remember(packs, {1, 2});
    Check(Has(packs, 1), "the target is remembered");
    Check(Has(packs, 2), "its pack's other member is remembered");
    Check(!Has(packs, 3), "another creature is not");
    Forget(packs, read);
    Check(Has(packs, 1) && Has(packs, 2), "a pack that has not fought yet stays");
    Remember(packs, {2, 1});
    Check(packs.size() == 1, "the same pack is one entry");

    // Packs are apart: one pack's fight does not forget another
    Remember(packs, {3});
    world[3].inFight = true;
    Forget(packs, read);
    world[3].inFight = false;
    Forget(packs, read);
    Check(!Has(packs, 3), "the pack that fought is forgotten");
    Check(Has(packs, 1) && Has(packs, 2), "the other pack stays");

    // A pack that fought and lost the party: forgotten once it has reset
    world[2].inFight = true;
    Forget(packs, read);
    Check(Has(packs, 1), "not forgotten while it fights");
    world[2].inFight = false;
    Forget(packs, read);
    Check(packs.empty(), "forgotten after the fight");

    // Dead: forgotten once no member is alive, not before
    Remember(packs, {1, 2});
    world[1].alive = false;
    Forget(packs, read);
    Check(Has(packs, 2), "kept while one member lives");
    world[2].alive = false;
    Forget(packs, read);
    Check(packs.empty(), "forgotten when all are dead");

    // A boss row that forces its pull
    Remember(packs, {3}, true);
    Check(packs.empty(), "a forced pull is not remembered");

    std::printf("dc-pull-memory-rules: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
