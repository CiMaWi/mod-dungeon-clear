/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCENCOUNTERACTS_H
#define _PLAYERBOT_DCENCOUNTERACTS_H

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "TestRun/DcTestRunRecord.h"

class Engine;
class Player;

// Which actions of the map's dungeon or raid strategy a test run's bots executed: a listener on their engines counts
// them per trigger and action, and an action nobody executed keeps its row with zeros. The rows are read off the
// strategy itself, so a new encounter needs no entry here.
class DcEncounterActs
{
public:
    // Listens on the engine the bot runs now and adds its strategy's rows. World thread, between map updates; asked
    // again every second, since a bot fights and rests on two engines (the first second of each stays uncounted).
    void Attach(Player* bot);
    std::vector<DcTestRunRecord::EncounterAction> Rows() const;

    // Shared with the listeners: an engine owns its own and may outlive the run.
    struct Tally
    {
        std::mutex mutex;
        std::vector<DcTestRunRecord::EncounterAction> rows;
        std::vector<std::unordered_set<std::uint64_t>> bots;   // per row: who executed it
        // (trigger object's name, action object's name) -> row; both may differ from the names in the strategy
        std::map<std::pair<std::string, std::string>, std::size_t> index;
    };

private:
    std::shared_ptr<Tally> _tally = std::make_shared<Tally>();
    std::unordered_set<Engine const*> _attached;
};

#endif  // _PLAYERBOT_DCENCOUNTERACTS_H
