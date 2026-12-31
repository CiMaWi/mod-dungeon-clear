/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWAITPLACERULES_H
#define _PLAYERBOT_DCWAITPLACERULES_H

#include <algorithm>
#include <array>
#include <string_view>

// Which actions a bot told to "wait here" does not take in a run, since they walk it off its place (groups-4 GD.1).
// Stock's other walks have their own rule for "stay". Not here, on purpose: the steps that save the bot (a hazard, a
// safe spot, an escape) and the way out, which ends the wait. Engine-free: tests/dc-wait-place-rules-selftest.cpp.
namespace DcWaitPlaceRules
{
    inline constexpr std::string_view kAssistCamp = "dungeon clear assist camp";

    inline constexpr std::array<std::string_view, 22> kWalks = {
        // A member's
        "dungeon clear hold at camp",
        "dungeon clear stay at camp",
        "dungeon clear assist camp combat",
        "dungeon clear regroup combat",
        "dungeon clear heal reposition",
        "dungeon clear hand in",
        "dungeon clear transit pack",
        "dungeon clear razorgore camp",
        "dungeon clear oc rider",
        "dungeon clear lyceum close up",
        "dungeon clear hakkar suppressor",
        "dungeon clear hakkar flame",
        "dungeon clear hakkar loot blood",
        // Stock's walk to a corpse or a chest, which knows no "stay". What lies at the bot's feet it still loots
        "move to loot",
        // The leader's walks and pulls. They stand from the word on: the run's hold follows it only at the party's
        // next look
        "dungeon clear advance",
        "dungeon clear pull",
        "dungeon clear engage trash",
        "dungeon clear engage boss",
        "dungeon clear room clear",
        "dungeon clear objective arrive",
        "dungeon clear leader assist",
        // An event under way stops at its next step. Its steps in a fight go on: those that save are among them
        "dungeon clear run event",
    };

    // Cheap enough for every action of every tick: whether the order needs to be asked at all.
    inline bool Asks(std::string_view action)
    {
        return action == kAssistCamp || std::find(kWalks.begin(), kWalks.end(), action) != kWalks.end();
    }

    // Whether the waiting bot leaves the action. It joins a fight that it reaches from its place: the tank within
    // `reach` (tankYards < 0: no tank).
    inline bool Refuses(std::string_view action, bool waits, float tankYards, float reach)
    {
        if (!waits || !Asks(action))
            return false;
        return action != kAssistCamp || tankYards < 0.0f || tankYards > reach;
    }
}

#endif
