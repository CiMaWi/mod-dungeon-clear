/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// Standalone check of a run's sections (src/Ai/Dungeon/DungeonClear/Util/DcSectionRules.h, dungeons WD29): every
// boss in exactly one section, the sections in the driver's pick order, the objective anchors between their
// neighbours, the start of section k at boss k-1 (the arrival point for section 1), every spawn in exactly one
// section (a tie goes to the earlier), a skipped-by-design boss makes no section, bosses sharing a kill bit end one
// section, and the `section` row's watch: once, never for a fight already running at the credit, never after the
// last boss. Run by the hub's `node tools/selftests.js --repo <mod-dungeon-clear>` (tests/selftests.json).
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcSectionRules.h"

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

using DcSectionRules::Point;

Point Boss(uint32_t entry, uint32_t bit, float x, float y, float z = 0.0f)
{
    Point p;
    p.entry = entry;
    p.encounterIndex = bit;
    p.orderKey = bit;
    p.boss = true;
    p.credited = true;
    p.x = x;
    p.y = y;
    p.z = z;
    return p;
}

Point Anchor(uint32_t entry, uint32_t key, float x, float y, uint32_t eventId = 0)
{
    Point p;
    p.entry = entry;
    p.encounterIndex = key;
    p.orderKey = key;
    p.boss = false;
    p.eventId = eventId;
    p.x = x;
    p.y = y;
    return p;
}

bool Has(std::vector<uint32_t> const& list, uint32_t value)
{
    return std::find(list.begin(), list.end(), value) != list.end();
}

// Every boss of the input that is not skipped sits in exactly one section.
bool EveryBossOnce(std::vector<Point> const& points, DcSectionRules::Model const& model)
{
    for (Point const& p : points)
    {
        if (!p.boss || p.skip)
            continue;
        int seen = 0;
        for (DcSectionRules::Section const& s : model.sections)
            for (Point const& b : s.bosses)
                if (b.entry == p.entry)
                    ++seen;
        if (seen != 1)
            return false;
    }
    return true;
}

// The sections' bosses are in the driver's order: order key ascending, the input's order at an equal key.
bool InPickOrder(DcSectionRules::Model const& model)
{
    for (size_t i = 0; i < model.sections.size(); ++i)
    {
        if (model.sections[i].number != i + 1)
            return false;
        if (i && model.sections[i].bosses.front().orderKey < model.sections[i - 1].bosses.front().orderKey)
            return false;
    }
    return true;
}

// Section k starts at boss k-1's place, section 1 at the arrival point.
bool StartsAtPreviousBoss(DcSectionRules::Model const& model, DcSectionRules::Pos const& arrival)
{
    for (size_t i = 0; i < model.sections.size(); ++i)
    {
        DcSectionRules::Pos const& s = model.sections[i].start;
        DcSectionRules::Pos want = arrival;
        if (i)
        {
            Point const& prev = model.sections[i - 1].bosses.front();
            want = {prev.x, prev.y, prev.z};
        }
        if (s.x != want.x || s.y != want.y || s.z != want.z)
            return false;
    }
    return true;
}

// Each anchor's key lies between the previous section's boss and its own section's boss.
bool AnchorsBetween(DcSectionRules::Model const& model)
{
    for (size_t i = 0; i < model.sections.size(); ++i)
    {
        DcSectionRules::Section const& s = model.sections[i];
        bool const last = i + 1 == model.sections.size();
        for (Point const& a : s.anchors)
        {
            if (i && a.orderKey < model.sections[i - 1].bosses.front().orderKey)
                return false;
            if (!last && a.orderKey > s.bosses.front().orderKey)
                return false;
        }
    }
    return true;
}
}  // namespace

int main()
{
    using DcSectionRules::Build;
    using DcSectionRules::Model;
    using DcSectionRules::Pos;
    using DcSectionRules::Watch;

    Pos const arrival{0.0f, 0.0f, 0.0f};

    // A plain run: three bosses along a corridor, an anchor between the first two, one after the last.
    {
        std::vector<Point> const points = {Boss(10, 0, 100, 0), Anchor(90, 1, 150, 0, 7), Boss(11, 1, 200, 0),
                                           Boss(12, 2, 300, 0), Anchor(91, 3, 350, 0)};
        Model const model = Build(points, arrival, {});
        Check(model.sections.size() == 3, "three bosses make three sections");
        Check(EveryBossOnce(points, model), "every boss in exactly one section");
        Check(InPickOrder(model), "sections in the driver's order");
        Check(StartsAtPreviousBoss(model, arrival), "section k starts at boss k-1, section 1 at the arrival");
        Check(AnchorsBetween(model), "anchors between their neighbours");
        Check(model.sections[1].anchors.size() == 1 && model.sections[1].anchors[0].entry == 90,
              "the anchor before boss 2 belongs to section 2");
        Check(model.sections[2].anchors.size() == 1 && model.sections[2].anchors[0].entry == 91,
              "an anchor after the last boss joins the last section");
        Check(model.sections[0].bossesBefore.empty() && model.sections[0].latchesBefore.empty(),
              "nothing is before section 1");
        Check(model.sections[2].bossesBefore == std::vector<uint32_t>({10, 11}), "section 3 has bosses 1 and 2 before");
        Check(Has(model.sections[2].latchesBefore, 90) && model.sections[2].eventsBefore == std::vector<uint32_t>({7}),
              "section 3 has the anchor and its scripted event before it");
        Check(model.sections[1].latchesBefore.empty() && model.sections[1].eventsBefore.empty(),
              "a section's own anchor is not before it");
        Check(model.SectionOfBoss(0) == 1 && model.SectionOfBoss(1) == 2 && model.SectionOfBoss(2) == 3,
              "a credited bit names its section");
        Check(model.SectionOfBoss(9) == 0, "an unknown bit names no section");

        // Every spawn in exactly one section: the nearest route point decides.
        Check(model.SectionOfSpawn(10, 5, 0) == 1, "a spawn by the arrival is section 1");
        Check(model.SectionOfSpawn(95, 5, 0) == 1, "a spawn at boss 1 is section 1");
        Check(model.SectionOfSpawn(160, 0, 0) == 2, "a spawn at the anchor before boss 2 is section 2");
        Check(model.SectionOfSpawn(340, 0, 0) == 3, "a spawn past the last boss is the last section");
        Check(model.SectionOfSpawn(125, 0, 0) == 1, "a spawn halfway between boss 1 and the anchor is the earlier");
        Check(model.SectionOfSpawn(250, 0, 0) == 2, "a spawn halfway between boss 2 and boss 3 is the earlier");
        bool allOne = true;
        for (float x = -50.0f; x <= 400.0f; x += 5.0f)
        {
            uint32_t const k = model.SectionOfSpawn(x, 3.0f, 0.0f);
            allOne = allOne && k >= 1 && k <= model.sections.size();
        }
        Check(allOne, "every spawn along the way gets one section");
    }

    // The input in another order (the roster is the driver's order; Build keeps it by order key, objective first).
    {
        std::vector<Point> const points = {Boss(12, 2, 300, 0), Anchor(91, 2, 280, 0), Boss(10, 0, 100, 0),
                                           Boss(11, 1, 200, 0)};
        Model const model = Build(points, arrival, {});
        Check(model.sections.size() == 3 && model.sections[0].bosses.front().entry == 10 &&
                  model.sections[1].bosses.front().entry == 11 && model.sections[2].bosses.front().entry == 12,
              "bosses sorted into the driver's order");
        Check(model.sections[2].anchors.size() == 1 && model.sections[2].anchors[0].entry == 91,
              "an anchor at the boss's own key belongs to that boss's section");
        Check(AnchorsBetween(model) && StartsAtPreviousBoss(model, arrival), "the sorted run keeps the invariants");
    }

    // An order override puts a boss of a later kill bit first; the sections follow the order, the bits stay.
    {
        Point late = Boss(20, 5, 100, 0);
        late.orderKey = 0;
        std::vector<Point> const points = {Boss(21, 1, 200, 0), late};
        Model const model = Build(points, arrival, {});
        Check(model.sections.size() == 2 && model.sections[0].bosses.front().entry == 20,
              "an order override leads the order");
        Check(model.SectionOfBoss(5) == 1 && model.SectionOfBoss(1) == 2, "credits still map by kill bit");
    }

    // A skipped-by-design boss makes no section and no route point.
    {
        Point skipped = Boss(31, 1, 200, 0);
        skipped.skip = true;
        std::vector<Point> const points = {Boss(30, 0, 100, 0), skipped, Boss(32, 2, 300, 0)};
        Model const model = Build(points, arrival, {});
        Check(model.sections.size() == 2, "the skipped boss makes no section");
        Check(EveryBossOnce(points, model), "every other boss in exactly one section");
        Check(model.SectionOfBoss(1) == 0, "the skipped boss's bit names no section");
        Check(model.SectionOfSpawn(200, 0, 0) == 1, "a spawn at the skipped boss goes to the earlier tie");
        Check(model.skipped == std::vector<uint32_t>({31}), "the skipped boss is listed");
    }

    // Two bosses sharing a kill bit end one section: the driver counts both done at one credit.
    {
        Point shared = Boss(41, 1, 210, 0);
        std::vector<Point> const points = {Boss(40, 0, 100, 0), Boss(42, 1, 200, 0), shared, Boss(43, 2, 300, 0)};
        Model const model = Build(points, arrival, {});
        Check(model.sections.size() == 3, "a shared kill bit makes one section");
        Check(EveryBossOnce(points, model), "each boss of the shared bit sits in one section");
        Check(model.sections[1].bosses.size() == 2 && model.sections[1].bosses.front().entry == 42,
              "the first of the shared bit leads its section");
        Check(model.sections[2].start.x == 200.0f, "the next section starts at the leading boss of the shared bit");
        Check(model.SectionOfBoss(1) == 2, "the shared bit names its one section");
        Check(model.sections[2].bossesBefore == std::vector<uint32_t>({40, 42, 41}),
              "both bosses of the shared bit are before the next section");
    }

    // A boss whose kill sets no kill bit is its own section, listed without a row.
    {
        Point quiet = Boss(51, 1, 200, 0);
        quiet.credited = false;
        std::vector<Point> const points = {Boss(50, 1, 100, 0), quiet, Boss(52, 2, 300, 0)};
        Model const model = Build(points, arrival, {});
        Check(model.sections.size() == 3, "an uncredited boss keeps its own section");
        Check(model.sections[0].credited && !model.sections[1].credited && model.sections[2].credited,
              "the uncredited section is marked as writing no row");
        Check(model.SectionOfBoss(1) == 1, "its bit still names the credited boss's section");
    }

    // A multi-floor place: two points close in x/y, far apart in height. Distance is three-dimensional.
    {
        std::vector<Point> const points = {Boss(60, 0, 100, 0, 0), Boss(61, 1, 104, 0, 40)};
        Model const model = Build(points, arrival, {});
        Check(model.SectionOfSpawn(103, 0, 2) == 1, "a spawn on the lower floor is the lower boss's section");
        Check(model.SectionOfSpawn(101, 0, 38) == 2, "a spawn on the upper floor is the upper boss's section");
    }

    // Authored waypoint hints are route points of their boss's section.
    {
        std::vector<Point> const points = {Boss(70, 0, 100, 0), Boss(71, 1, 200, 0)};
        DcSectionRules::Hint hint;
        hint.bossEntry = 71;
        hint.x = 100;
        hint.y = 80;
        Model const model = Build(points, arrival, {hint});
        Check(model.SectionOfSpawn(100, 75, 0) == 2, "a spawn by a hint of boss 2 is section 2");
        Check(model.SectionOfSpawn(100, 30, 0) == 1, "a spawn nearer boss 1 stays section 1");
        DcSectionRules::Hint stray;
        stray.bossEntry = 99;
        Model const strayModel = Build(points, arrival, {stray});
        Check(strayModel.route.size() == 3, "a hint of a boss outside the roster is no route point");
    }

    // An authored start (WD23-iii) names the boss its section follows: only that section starts there, and it is no
    // route point.
    {
        std::vector<Point> const points = {Boss(75, 0, 100, 0), Boss(76, 1, 200, 0), Boss(77, 2, 300, 0)};
        DcSectionRules::Hint start;
        start.bossEntry = 76;
        start.x = 210;
        start.y = 5;
        start.z = 1;
        Model const model = Build(points, arrival, {}, {start});
        Check(model.sections[2].start.x == 210 && model.sections[2].start.y == 5 && model.sections[2].start.z == 1,
              "the section after boss 76 starts at its authored start");
        Check(model.sections[1].start.x == 100 && model.sections[0].start.x == arrival.x,
              "the other sections start at the previous boss and the arrival");
        Check(model.route.size() == 4, "an authored start is no route point");
        DcSectionRules::Hint first;
        first.bossEntry = 75;
        first.x = 50;
        Model const firstModel = Build(points, arrival, {}, {first});
        Check(firstModel.sections[1].start.x == 50 && firstModel.sections[2].start.x == 200,
              "a start after boss 1 moves section 2's start only");
    }

    // No bosses: no sections, and no spawn has one.
    {
        Model const model = Build({Anchor(80, 0, 10, 0)}, arrival, {});
        Check(model.sections.empty() && model.SectionOfSpawn(10, 0, 0) == 0, "a roster without bosses has no section");
    }

    // The `section` row's watch: armed at a credit, written at the next fight's start, once.
    {
        Watch watch;
        DcSectionRules::OnBossDown(watch, 1, 3);
        Check(DcSectionRules::OnLook(watch, false) == 0, "no row while the boss's own fight goes on");
        Check(DcSectionRules::OnLook(watch, true) == 1, "the next fight's start writes section 1");
        Check(DcSectionRules::OnLook(watch, true) == 0, "the row is written once");

        Watch last;
        DcSectionRules::OnBossDown(last, 3, 3);
        Check(DcSectionRules::OnLook(last, true) == 0, "no row after the last boss");

        Watch none;
        DcSectionRules::OnBossDown(none, 0, 3);
        Check(DcSectionRules::OnLook(none, true) == 0, "a credit outside the sections arms nothing");

        Watch twice;
        Check(DcSectionRules::OnBossDown(twice, 1, 4) == 0, "a first credit writes nothing at once");
        Check(DcSectionRules::OnBossDown(twice, 2, 4) == 1, "a second credit in one fight writes the earlier section");
        Check(DcSectionRules::OnLook(twice, true) == 2, "the next fight's start writes the later section");

        Watch backwards;
        DcSectionRules::OnBossDown(backwards, 3, 5);
        Check(DcSectionRules::OnBossDown(backwards, 2, 5) == 3, "a credit out of order writes the pending section");
        Check(DcSectionRules::OnLook(backwards, true) == 2, "and keeps its own for the next pull");

        Watch thenLast;
        DcSectionRules::OnBossDown(thenLast, 2, 3);
        Check(DcSectionRules::OnBossDown(thenLast, 3, 3) == 2, "the last boss in one fight writes the pending one");
        Check(DcSectionRules::OnLook(thenLast, true) == 0, "the last boss down before the next pull ends the watch");

        Watch outside;
        DcSectionRules::OnBossDown(outside, 1, 3);
        Check(DcSectionRules::OnBossDown(outside, 0, 3) == 0, "a credit outside the sections writes nothing");
        Check(DcSectionRules::OnLook(outside, true) == 1, "and leaves the pending section armed");
    }

    std::cout << "dc-section-rules: " << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
