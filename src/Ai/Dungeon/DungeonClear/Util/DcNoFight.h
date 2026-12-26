/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCNOFIGHT_H
#define _PLAYERBOT_DCNOFIGHT_H

class Player;
class Position;
class Unit;

// A creature nobody can reach is no fight (dungeons WF1b): the game's side of DcNoFightRules. The memory is the run
// owner's; each member leaves a remembered creature alone through playerbots' own target test (CombatTarget::
// LeaveAlone), which its pickers, its attack door, `invalid target` and the driver's candidate scans all ask.
namespace DcNoFight
{
    // One look of a member of a live run at what holds it, every kTickMs; both engines run it.
    void Tick(Player* bot);

    // Invisible to the party or immune to players (DcNoFightRules::Hidden): not to be engaged until it comes out.
    bool Hidden(Player* bot, Unit* unit);

    // Does this member leave the unit alone? A read of its own marks; false for a player without a bot AI.
    bool Is(Player* member, Unit const* unit);

    // Is the member in combat, and only with such creatures?
    bool HeldOnly(Player* member);

    // Must the rest gate keep its floors although members are flagged? Every flagged member is HeldOnly and the wait's
    // bound is not over: they are let go once the party stands clear, so the wait can be met.
    bool RestCanBeMet(Player* bot);

    // The leader waits for the party's rest: true with `stepTo` when he goes back to where the party can rest,
    // `riding` while such a step runs.
    bool StepBack(Player* leader, Position& stepTo, bool& riding);

    // The hatch's clear for a member HeldOnly: the creatures let go of the whole party at once, since a heal or a buff
    // for a member still held takes a cleared one back in.
    void LetGo(Player* bot);
}

#endif  // _PLAYERBOT_DCNOFIGHT_H
