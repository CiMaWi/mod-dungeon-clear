/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "TestRun/DcEncounterActs.h"

#include <set>

#include "AiObjectContext.h"
#include "DungeonStrategyContext.h"
#include "Engine.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "RaidStrategyContext.h"

namespace
{
    std::set<std::string> const& EncounterStrategies()
    {
        static std::set<std::string> const names = []
        {
            std::set<std::string> all = DungeonStrategyContext().supports();
            all.merge(RaidStrategyContext().supports());
            return all;
        }();
        return names;
    }

    class ActsListener : public ActionExecutionListener
    {
    public:
        ActsListener(std::shared_ptr<DcEncounterActs::Tally> tally, std::uint64_t bot)
            : _tally(std::move(tally)), _bot(bot) {}

        bool Before(Action* /*action*/, Event /*event*/) override { return true; }
        bool AllowExecution(Action* /*action*/, Event /*event*/) override { return true; }
        bool OverrideResult(Action* /*action*/, bool executed, Event /*event*/) override { return executed; }

        void After(Action* action, bool executed, Event event) override
        {
            std::pair<std::string, std::string> const key(event.GetSource(), action->getName());
            std::lock_guard<std::mutex> lock(_tally->mutex);
            auto const it = _tally->index.find(key);
            if (it == _tally->index.end())
                return;
            DcTestRunRecord::EncounterAction& row = _tally->rows[it->second];
            if (!executed)
            {
                ++row.failed;
                return;
            }
            ++row.ran;
            _tally->bots[it->second].insert(_bot);
            row.bots = static_cast<std::uint32_t>(_tally->bots[it->second].size());
        }

    private:
        std::shared_ptr<DcEncounterActs::Tally> _tally;
        std::uint64_t _bot;
    };
}

void DcEncounterActs::Attach(Player* bot)
{
    PlayerbotAI* const botAI = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
    Engine* const engine = botAI ? botAI->GetCurrentEngine() : nullptr;
    if (!engine || _attached.count(engine))
        return;

    AiObjectContext* const context = botAI->GetAiObjectContext();
    bool found = false;
    for (std::string const& name : engine->GetStrategies())
    {
        Strategy* const strategy = EncounterStrategies().count(name) ? engine->GetStrategy(name) : nullptr;
        if (!strategy)
            continue;
        found = true;

        std::vector<TriggerNode*> nodes;
        strategy->builtFor = botAI->GetState();
        strategy->InitTriggers(nodes);
        for (TriggerNode* const node : nodes)
        {
            Trigger* const trigger = context->GetTrigger(node->getName());
            for (NextAction& next : node->getHandlers())
            {
                Action* const action = context->GetAction(next.getName());
                std::pair<std::string, std::string> const key(trigger ? trigger->getName() : node->getName(),
                                                              action ? action->getName() : next.getName());
                std::lock_guard<std::mutex> lock(_tally->mutex);
                if (!_tally->index.emplace(key, _tally->rows.size()).second)
                    continue;
                DcTestRunRecord::EncounterAction row;
                row.strategy = name;
                row.trigger = node->getName();
                row.action = next.getName();
                _tally->rows.push_back(std::move(row));
                _tally->bots.emplace_back();
            }
            delete node;
        }
    }
    // The strategy comes with the map: an engine without one yet is asked again
    if (!found)
        return;
    _attached.insert(engine);
    engine->AddActionExecutionListener(new ActsListener(_tally, bot->GetGUID().GetRawValue()));
}

std::vector<DcTestRunRecord::EncounterAction> DcEncounterActs::Rows() const
{
    std::lock_guard<std::mutex> lock(_tally->mutex);
    return _tally->rows;
}
