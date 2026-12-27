/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of a follower's first enemy (src/Ai/Dungeon/DungeonClear/Util/DcAssistPickRules.h, class combat
// KE2c). Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcAssistPickRules.h"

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

using namespace DcAssistPickRules;

constexpr Place NEAR_SEEN{true, 5.0f};
constexpr Place FAR_SEEN{true, 25.0f};
constexpr Place NEAR_UNSEEN{false, 5.0f};
constexpr Place FAR_UNSEEN{false, 25.0f};
constexpr Place HELD_SEEN{true, 5.0f, true};
constexpr Place HELD_UNSEEN{false, 5.0f, true};

bool Yes() { return true; }
bool No() { return false; }
}  // namespace

int main()
{
    Check(Sooner(FAR_SEEN, NEAR_SEEN, Yes), "two in sight: the kill order, not the distance");
    Check(!Sooner(NEAR_SEEN, FAR_SEEN, No), "two in sight: the nearer one is not first for being near");
    Check(Sooner(FAR_SEEN, NEAR_UNSEEN, No), "one in sight before a nearer one that is not");
    Check(!Sooner(NEAR_UNSEEN, FAR_SEEN, Yes), "one out of sight never before one in sight");
    Check(Sooner(NEAR_UNSEEN, FAR_UNSEEN, No), "two out of sight: the nearer one");
    Check(!Sooner(FAR_UNSEEN, NEAR_UNSEEN, Yes), "two out of sight: not the farther one, whatever the kill order says");
    Check(!Sooner(HELD_SEEN, FAR_UNSEEN, Yes), "a held one never before a free one, though it alone is in sight");
    Check(Sooner(FAR_SEEN, HELD_SEEN, No), "a free one before a held one, whatever the kill order says");
    Check(Sooner(HELD_SEEN, HELD_UNSEEN, No), "two held ones: the one in sight");
    Check(!Sooner(NEAR_UNSEEN, NEAR_UNSEEN, Yes), "never before itself");

    std::cout << "dc-assist-pick-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
