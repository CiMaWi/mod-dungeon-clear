/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of what a bot told to "wait here" leaves (src/Ai/Dungeon/DungeonClear/Util/DcWaitPlaceRules.h,
// groups-4 GD.1). The names are checked against the module's action context, so a renamed action fails here.
// Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcWaitPlaceRules.h"

int main()
{
    using namespace DcWaitPlaceRules;
    int passed = 0;
    int failed = 0;
    auto check = [&](bool ok, std::string const& what)
    {
        if (ok)
            ++passed;
        else
        {
            ++failed;
            std::cout << "FAIL: " << what << "\n";
        }
    };

    std::string const self = __FILE__;
    std::string const tests = self.substr(0, self.find_last_of("/\\") + 1);
    // Stock's walk to the loot is an action of mod-playerbots, the module beside this one
    std::string context;
    for (char const* const path : {"../src/Ai/Dungeon/DungeonClear/DungeonClearActionContext.h",
                                   "../../mod-playerbots/src/Ai/Base/ActionContext.h"})
    {
        std::ifstream file(tests + path);
        context.append(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    auto const exists = [&](std::string_view name)
    { return context.find("creators[\"" + std::string(name) + "\"]") != std::string::npos; };

    for (std::string_view const walk : kWalks)
    {
        std::string const name(walk);
        check(exists(walk), name + " is an action");
        check(Asks(walk) && Refuses(walk, true, 1.0f, 30.0f), name + ": a waiting bot leaves it, also beside the tank");
        check(!Refuses(walk, false, 100.0f, 30.0f), name + ": any other bot takes it");
    }

    check(exists(kAssistCamp), "the assist is an action");
    check(!Refuses(kAssistCamp, true, 30.0f, 30.0f), "a waiting bot joins the fight that it reaches");
    check(Refuses(kAssistCamp, true, 30.5f, 30.0f), "not one farther off");
    check(Refuses(kAssistCamp, true, -1.0f, 30.0f), "nor one without a tank");
    check(!Refuses(kAssistCamp, false, 100.0f, 30.0f), "any other bot goes to it");

    check(Refuses("move to loot", true, 1.0f, 30.0f), "a waiting bot does not walk to a corpse");
    check(!Asks("open loot"), "it loots the one it stands at");

    check(Asks("dungeon clear run event"), "a waiting leader does not walk its event on");

    // What saves the bot, and the way out. The event's steps in a fight are among the first
    for (std::string_view const kept :
         {"dungeon clear hazard vacate", "dungeon clear hor stay ahead", "dungeon clear iron hall safe spot",
          "dungeon clear leave instance", "dungeon clear wipe recovery",
          "dungeon clear run event combat"})
        check(exists(kept) && !Asks(kept) && !Refuses(kept, true, 100.0f, 30.0f), std::string(kept) + " is kept");

    std::cout << "dc-wait-place-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
