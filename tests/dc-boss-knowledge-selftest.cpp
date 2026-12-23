/*
 * Offline check of DcBossKnowledge (living-world pve-development WPE22b):
 * with an empty book no knowledge row applies, every way-through row does.
 */

#include <cstdio>

#include "Ai/Dungeon/DungeonClear/Data/DcBossKnowledge.h"

namespace
{
    int passed = 0;
    int failed = 0;

    void Check(bool ok, char const* what, uint32_t id = 0)
    {
        if (ok)
        {
            ++passed;
            return;
        }
        ++failed;
        std::printf("FAIL: %s (%u)\n", what, id);
    }
}

int main()
{
    using namespace DcBossKnowledge;

    EncounterBookRules::View const nothing;
    EncounterBookRules::View const everything{.All = true};

    for (Row const& row : kFights)
    {
        uint32_t const encounter = EncounterFor(row.registry, row.mapId, row.entry);
        Check(encounter == row.encounter && encounter != WAY_THROUGH, "a listed row names its fight", row.entry);
        Check(!Applies(encounter, nothing), "an empty book holds a knowledge row back", row.entry);
        Check(Applies(encounter, everything), "knowing all applies a knowledge row", row.entry);

        EncounterBookRules::View cleared;
        cleared.Opened.insert(row.encounter);
        Check(Applies(encounter, cleared), "a cleared fight applies its row", row.entry);
    }

    // Way-through rows of each registry: the drake hall's order, a combat bug, a creature of no encounter, the
    // pull-backs that only make a boss reachable.
    struct Way
    {
        Registry registry;
        uint32_t mapId;
        uint32_t entry;
    };
    Way const ways[] = {
        { Registry::TargetExclusion, 469, 11983 }, { Registry::TargetExclusion, 604, 29982 },
        { Registry::TargetExclusion, 532, 17211 }, { Registry::TargetExclusion, 668, 36954 },
        { Registry::RoomAggro, 429, 14354 },       { Registry::BossPullback, 230, 9499 },
        { Registry::BossPullback, 309, 14517 },
    };
    for (Way const& way : ways)
    {
        uint32_t const encounter = EncounterFor(way.registry, way.mapId, way.entry);
        Check(encounter == WAY_THROUGH && Applies(encounter, nothing), "a way-through row applies", way.entry);
    }

    std::printf("dc-boss-knowledge: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
