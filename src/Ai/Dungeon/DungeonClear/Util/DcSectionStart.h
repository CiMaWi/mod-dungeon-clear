/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSECTIONSTART_H
#define _PLAYERBOT_DCSECTIONSTART_H

#include <optional>
#include <string>
#include <vector>

#include "Common.h"
#include "DcSectionStartRules.h"
#include "ObjectGuid.h"

class Player;

// The section fixture (dungeons WD30, test only): `dc section <bot> <k> [wing]` starts the bot's all-bot party at
// section k of its instance, with sections 1..k-1 left as a party that cleared them would leave them. The decisions
// are DcSectionStartRules.h's; this file applies them in the game, on the world thread (the console's and the world
// tick's), never on a map's:
// - every creature of an earlier section that a clear kills dies (Unit::KillSelf: its script's and SmartAI's death
//   handling run, its respawn row is written, no loot, no reward): the earlier bosses whatever their flags, else a
//   creature unfriendly to the party, attackable, selectable, no critter, no trigger, with no NPC flag (talking
//   prisoners and escorts stay), and the creatures the earlier events' kill steps name whatever their flags. A
//   self-kill credits no encounter: the earlier sections' kill bits are set in the instance's completed mask (saved),
//   which a run reads as bosses done;
// - the earlier anchored events' object uses are made by the leader (GameObject::Use, as the event's step does: the
//   object's script sets its instance data), each only while the object is ready and the step's skip data is unmet;
// - the doors the earlier events wait on (their WaitForGameObjectState steps) are set to the wanted state;
// - an earlier event whose end only its script makes is driven (DcSectionStartRules::Driven, WD32): its steps in order
//   with the leader through the run's own step performer (DungeonEventExecutor::RunStep, the run's progress value),
//   the party teleported to its anchor and to the places the run walks (a performer's own walk is followed by a
//   teleport), a named kill by the leader's full damage (Unit::DealDamage: a corpse with loot), a clear around its
//   place (KillSelf), the summons unfriendly to the party near the leader killed by the sweep meanwhile, the
//   creatures a drive still needs spared; a drive step that cannot finish or times out drops the fixture with a
//   `fixture failed` row (DcRunRowRules::kFixtureFailed) and a WARN line naming the event and the step;
// - an earlier escort ended by a later boss (DcSectionStartRules::Unfinishable), or an earlier boss with no spawn on
//   a map whose script keeps boss states (a summoned boss: its state would stay open), refuses the start;
// - deaths can start timed sequences that summon more: the fixture sweeps again every second until none died for a
//   while (DcSectionStartRules::Settled), then teleports the party to the section's start, waits for the leader's
//   arrival (at most 10 s), starts the run as `dc start` does and marks the earlier roster entries and conditional
//   events passed in it.
namespace DcSectionStart
{
    // The bot-less sections of `mapId` (wing: an isolated wing's token, else empty), as `dc sections` lists them.
    // `refusal` is set when the wing is unknown.
    DcSectionRules::Model BotlessModel(uint32 mapId, std::string const& wing, bool haveArrival,
                                       DcSectionRules::Pos const& arrival, std::string& refusal);

    // The map's scripted events as the fixture reads them: the conditional ones and those of the model's anchors.
    std::vector<DcSectionStartRules::Event> Events(uint32 mapId, DcSectionRules::Model const& model);

    // Begins the fixture for `bot`'s party; the console reply after `<bot>: `, `refused: <why>` when nothing was done.
    // `arrival`: the map's entrance when the caller knows it (a test run's own); else the catalogue's, else the map's
    // entrance trigger.
    std::string Begin(Player* bot, uint32 section, std::string const& wing,
                      std::optional<DcSectionRules::Pos> const& arrival = std::nullopt);

    // Why section `section` of `bot`'s instance cannot be started directly, whoever asks; empty when it can. Changes
    // nothing.
    std::string CannotStart(Player* bot, uint32 section, std::string const& wing,
                            std::optional<DcSectionRules::Pos> const& arrival = std::nullopt);

    // A start begun with `bot` has neither started its run nor been dropped yet.
    bool IsPending(ObjectGuid bot);

    // `dc state <bot> <tag>` (test only, WD32): one line `DCSTATE <tag> <bot> map= mask= save= boss= data= go= npc=`
    // of the bot's instance (completed mask, the script's save string, every boss state, the instance data the map's
    // events read, the doors, buttons and event objects loaded with their states, the event creatures alive), logged
    // and returned, so a hub script can diff a fixture's state against a real clear's.
    std::string State(Player* bot, std::string const& tag);

    // World tick: the pending fixtures' sweeps, teleports and starts and drives. A no-op while none is pending.
    void Tick(uint32 diff);
}

#endif  // _PLAYERBOT_DCSECTIONSTART_H
