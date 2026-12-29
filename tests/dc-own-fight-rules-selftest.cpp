/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of "a member of a dungeon run opens no fight of its own" (src/Ai/Dungeon/DungeonClear/Util/
// DcOwnFightRules.h, dungeons WD23-ii): which actions are the bot's own fight pickers, and when they stay off. Run by
// the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <iostream>
#include <string>

#include "Ai/Dungeon/DungeonClear/Util/DcOwnFightRules.h"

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

DcOwnFightRules::Facts Facts(bool inInstance, bool runLive, bool ownerAway, bool walkingOut)
{
    DcOwnFightRules::Facts facts;
    facts.inInstance = inInstance;
    facts.runLive = runLive;
    facts.ownerAway = ownerAway;
    facts.walkingOut = walkingOut;
    return facts;
}
}  // namespace

int main()
{
    using DcOwnFightRules::IsOwnFightPicker;
    using DcOwnFightRules::Refuses;

    // The pickers: the quest executor and its attack door, grinding, wandering, the stock pulls.
    Check(IsOwnFightPicker("new rpg attack quest target"), "the quest attack door is an own-fight picker");
    Check(IsOwnFightPicker("new rpg status update"), "the rpg executor is one");
    Check(IsOwnFightPicker("attack anything"), "grinding's attack is one");
    Check(IsOwnFightPicker("grind"), "grind is one");
    Check(IsOwnFightPicker("travel"), "travel is one");
    Check(IsOwnFightPicker("pull start") && IsOwnFightPicker("reach pull") && IsOwnFightPicker("pull action"),
          "the stock pulls are");
    Check(IsOwnFightPicker("move random"), "random moves are");
    // Not the run's own actions, nor defence and support.
    Check(!IsOwnFightPicker("dungeon clear leave instance"), "the walk out is the run's, not a picker");
    Check(!IsOwnFightPicker("dungeon clear pull"), "the run's pull is not a picker");
    Check(!IsOwnFightPicker("dps assist") && !IsOwnFightPicker("tank assist"), "assisting the party is not");
    Check(!IsOwnFightPicker("reach melee") && !IsOwnFightPicker("follow"), "reaching a target, following are not");
    Check(!IsOwnFightPicker("food") && !IsOwnFightPicker("drink") && !IsOwnFightPicker("loot"),
          "eating, drinking, looting are not");

    // Assisting joins a fight, it opens none on a marked creature that fights nobody.
    using DcOwnFightRules::AssistOpensFight;
    Check(AssistOpensFight("tank assist", true, false) && AssistOpensFight("dps assist", true, false),
          "an assist against a creature that fights nobody opens a fight");
    Check(!AssistOpensFight("tank assist", true, true), "against one that fights it joins");
    Check(!AssistOpensFight("dps assist", false, false), "without a target there is nothing to open");
    Check(!AssistOpensFight("dungeon clear pull", true, false), "the run's pull is no assist");

    // When the bot opens no fight of its own.
    Check(Refuses(Facts(true, true, false, false)), "a member of a live run inside: no own fight (leader or not)");
    Check(Refuses(Facts(true, false, true, false)),
          "the owner away on its way back, the member inside waits: no own fight");
    Check(Refuses(Facts(true, false, false, true)), "walking out after the run: no own fight on the way");
    Check(Refuses(Facts(true, true, true, true)), "all at once: no own fight");
    Check(!Refuses(Facts(true, false, false, false)), "inside with no run and no walk out: its own AI decides");
    Check(!Refuses(Facts(false, false, false, false)), "outside an instance: its own AI decides");
    Check(!Refuses(Facts(false, true, true, true)), "outside an instance, stale run facts: its own AI decides");

    // A person's dungeon party has no run while the person goes first, or before the start (groups-3 GC15).
    DcOwnFightRules::Facts person;
    person.personsParty = true;
    Check(!Refuses(person), "outside an instance a person's party: its own AI decides");
    person.inInstance = true;
    Check(Refuses(person), "inside with a person and no run: the person decides every pull");

    std::cout << "dc-own-fight-rules: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
