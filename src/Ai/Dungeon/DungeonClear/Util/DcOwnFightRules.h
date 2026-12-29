/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCOWNFIGHTRULES_H
#define _PLAYERBOT_DCOWNFIGHTRULES_H

#include <string_view>

// The game-free half of "a member of a dungeon run opens no fight of its own" (dungeons WD23-ii): inside the run's
// instance the run decides every pull, so the bot's own pickers (questing, grinding, wandering, the stock pulls) stay
// off for every member while the run is live, paused or its owner away, and while the member walks out after the
// run. In a person's dungeon party they stay off without a run too (groups-3 GC15): before its start, and while the
// person goes first, who then decides every pull. Defending itself (the combat engine against what attacks it) is
// untouched. The reader (DcOwnFight::Refuses, Util/DcOwnFight.h, defined in Multiplier/DungeonClearMultiplier.cpp)
// gathers the facts;
// pinned by tests/dc-own-fight-rules-selftest.cpp.
namespace DcOwnFightRules
{
    // Wander-style autonomous navigation (grind, rpg, travel): what drives a bot around the world on its own, and
    // through the rpg executors the quest and gather attacks.
    inline bool IsWander(std::string_view name)
    {
        return name.find("grind") != std::string_view::npos || name.find("rpg") != std::string_view::npos ||
               name == "travel" || name.find("travel ") != std::string_view::npos;
    }

    // The stock proactive engagement: the bot's own target picking that walks it to a creature and pulls.
    inline bool IsProactiveEngage(std::string_view name)
    {
        return name == "attack anything" || name == "move random" || name == "pull action" || name == "pull start" ||
               name == "reach pull";
    }

    // An action through which the bot would open a fight of its own.
    inline bool IsOwnFightPicker(std::string_view name) { return IsWander(name) || IsProactiveEngage(name); }

    // A creature with a raid mark, as a bot that opens no fight of its own sees it
    struct Mark
    {
        bool fights = false;     // it is in combat
        bool summoned = false;   // a summon (a totem, an add), no creature of the instance's own packs
        bool passive = false;    // it never attacks by itself
        bool botFights = false;  // the bot is in combat
    };

    // The bot's target picks leave the mark out. They take a marked creature before every other, but a mark says who
    // dies first, not when the pull is: after a wipe it stays on a creature that went home, and a person marks the next
    // pack early. Left out of the pick, it neither opens a fight nor keeps the bot from the one that runs. A summon or a
    // passive creature marked during the bot's fight belongs to that fight, though it may never be in combat itself
    inline bool LeavesMarkOut(Mark const& mark)
    {
        return !mark.fights && !(mark.botFights && (mark.summoned || mark.passive));
    }

    struct Facts
    {
        bool inInstance = false;  // the bot stands in a dungeon or raid instance
        bool runLive = false;     // its party's run owner stands in this instance with the run enabled (paused or not)
        bool ownerAway = false;   // the run's owner is away on its own way back (the member's live away marker)
        bool walkingOut = false;  // the member walks out of this instance after the run (its exit walk)
        bool personsParty = false;  // its group is a dungeon purpose's party with a person
    };

    // The bot opens no fight of its own.
    inline bool Refuses(Facts const& facts)
    {
        return facts.inInstance && (facts.runLive || facts.ownerAway || facts.walkingOut || facts.personsParty);
    }
}

#endif
