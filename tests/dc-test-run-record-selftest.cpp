/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of what schema 16 of the test-run record adds (src/TestRun/DcTestRunRecord.cpp, pve-development
// WPE13b): the killing blow and the victim's last action on a death, a boss's least health over the run, and every
// encounter action with its counts, zeros included. The teardown snapshot is stubbed: it needs the core. Run by the
// hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#define _CRT_SECURE_NO_WARNINGS  // getenv in the record's file
#include <iostream>
#include <sstream>
#include <string>

#include "TestRun/DcTestRunRecord.cpp"

void DcDiag::AppendJson(std::ostringstream& s, Snapshot const& /*snap*/)
{
    s << "null";
}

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

void Has(std::string const& line, std::string const& part, std::string const& what)
{
    Check(line.find(part) != std::string::npos, what);
}
}

int main()
{
    using namespace DcTestRunRecord;

    std::string const empty = ToJsonl(Record());
    Has(empty, R"("schema":16)", "schema");
    Has(empty, R"("deaths":[],"bossFights":[],"encounterActions":[],"loot":[])", "empty lists stay lists");

    Record r;
    DeathEntry spell;
    spell.t = 90;
    spell.name = "Bot";
    spell.opponent = "Boss";
    spell.opponentEntry = 644;
    spell.onBoss = true;
    spell.killer = "The \"Add\"";
    spell.killerEntry = 645;
    spell.killerSpell = 6304;
    spell.killerSpellName = "Slam";
    spell.blow = "spell";
    spell.victimAction = "leave lava";
    r.deaths.push_back(spell);
    DeathEntry unseen;
    unseen.t = 95;
    unseen.name = "Other";
    r.deaths.push_back(unseen);

    NoteBossHealth(r.bossFights, 644, "Boss", 60, 80);
    NoteBossHealth(r.bossFights, 644, "Boss", 70, 12);
    NoteBossHealth(r.bossFights, 646, "Next", 75, 101);
    NoteBossHealth(r.bossFights, 644, "Boss", 80, 100);  // it reset: the least stays
    Check(r.bossFights.size() == 2, "one row per boss");

    r.encounterActions.push_back({"raid", "in lava", "leave lava", 3, 1, 2});
    r.encounterActions.push_back({"raid", "bomb", "run", 0, 0, 0});

    std::string const line = ToJsonl(r);
    Has(line,
        R"("onBoss":true,"killer":"The \"Add\"","killerEntry":645,"killerSpell":6304,"killerSpellName":"Slam",)"
        R"("blow":"spell","victimAction":"leave lava"},{)",
        "the killing blow");
    Has(line, R"("killer":"","killerEntry":0,"killerSpell":0,"killerSpellName":"","blow":"","victimAction":""}])",
        "a death nobody saw keeps empty fields");
    Has(line,
        R"("bossFights":[{"entry":644,"name":"Boss","t":60,"lowestPct":12},{"entry":646,"name":"Next","t":75,)"
        R"("lowestPct":100}])",
        "least health per boss");
    Has(line,
        R"("encounterActions":[{"strategy":"raid","trigger":"in lava","action":"leave lava","ran":3,"failed":1,)"
        R"("bots":2},{"strategy":"raid","trigger":"bomb","action":"run","ran":0,"failed":0,"bots":0}],"loot":[)",
        "encounter actions, zeros included");

    std::cout << "dc-test-run-record: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
