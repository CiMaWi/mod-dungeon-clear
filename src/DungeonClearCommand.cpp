/*
 * mod-dungeon-clear — DungeonClearCommand.cpp
 *
 * Slash command `.dc on|off|skip|status|bosses`. A convenience entry point that
 * works with zero config (unlike the chat keywords, which need the
 * "dungeon clear" strategy applied — see DungeonClearModule.cpp).
 *
 * Each subcommand dispatches the matching DungeonClear action ("dc on", …) to
 * the issuing player's tank bot(s) via PlayerbotAI::DoSpecificAction. The
 * actions already self-authorize (owner must be a real player in the bot's
 * group) and self-gate (e.g. `dc on` is tank-only), so we carry the issuing
 * player as the Event owner and let the existing action logic decide.
 */

#include "ScriptMgr.h"
#include "Chat.h"
#include "ChatCommand.h"
#include "Group.h"
#include "InstanceSaveMgr.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "StringFormat.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "PlayerbotAIConfig.h"

#include "DcModuleEnable.h"
#include "DcStrategyGate.h"
#include "DungeonClearDispatch.h"
#include "BgQueueFill/DcBgQueueFillManager.h"
#include "DungeonQueueFill/DcDungeonQueueFillManager.h"
#include "Lab/DcLabManager.h"
#include "TestRun/DcTestDriver.h"
#include "TestRun/DcTestDungeonRegistry.h"
#include "TestRun/DcTestGearTiers.h"
#include "TestRun/DcTestPlan.h"
#include "TestRun/DcTestPlanManager.h"
#include "TestRun/DcTestRunManager.h"
#include "Util/DcPlayerbotsConfig.h"
#include "Util/DcSpectator.h"
#include "Util/DcWatchHop.h"
#include "Ai/Dungeon/DungeonClear/Settings/DcSettings.h"
#include "Ai/Dungeon/DungeonClear/Settings/DcSettingsRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearUtil.h"
#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPlayerbotCompat.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Data/CreatureSpawnEntry.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonEventRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonWingRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSectionRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSectionStart.h"
#include "DungeonCatalog.h"

using namespace Acore::ChatCommands;

namespace
{
    // Master switch, checked at the top of every `.dc` subcommand. With the
    // module disabled nothing is registered with mod-playerbots, so a dispatch
    // would silently do nothing at all — say why instead of leaving the operator
    // to guess. Returns true when the command must stop here.
    // See DcModuleEnable.h.
    bool DcDisabledNotice(ChatHandler* handler)
    {
        if (DcModule::IsEnabled())
            return false;

        handler->SendSysMessage(
            "mod-dungeon-clear is disabled on this server (DungeonClear.Enable = 0 "
            "in mod_dungeon_clear.conf). Set it to 1 and restart the worldserver.");
        return true;
    }

    bool RunDcCommand(ChatHandler* handler, std::string const& action, std::string const& param = "")
    {
        if (DcDisabledNotice(handler))
            return true;

        Player* issuer = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        if (!issuer)
        {
            handler->SendSysMessage("This command must be used in-game.");
            return true;
        }

        if (!DungeonClearDispatch::DispatchToTankBots(issuer, action, param))
            handler->SendSysMessage("No tank bot found in your group.");

        return true;
    }

    // Format a resolved raw double per the registry type, so the printout reads
    // the way the conf line is written (true/false, ints, floats).
    std::string FormatDcValue(DcSettingDef const& d, double raw)
    {
        switch (d.type)
        {
            case DcType::Bool:
                return raw != 0.0 ? "true" : "false";
            case DcType::UInt:
            case DcType::Int:
                return Acore::StringFormat("{}", static_cast<int64>(std::lround(raw)));
            case DcType::Float:
            default:
                return Acore::StringFormat("{:.2f}", raw);
        }
    }

    // Dumps every DungeonClear tunable as the module actually reads it: the live
    // conf/default value, plus the per-run effective value when the issuer's run
    // has an addon override active. This is a pure read of sConfigMgr through the
    // DcSettings accessor, so it reflects exactly what the AI sees this tick —
    // use it to confirm whether a conf edit took effect (no `.reload config`).
    bool HandleConfig(ChatHandler* handler)
    {
        if (DcDisabledNotice(handler))
            return true;

        Player* issuer = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        if (!issuer)
        {
            handler->SendSysMessage("This command must be used in-game.");
            return true;
        }

        // Resolve the run owner (leader tank) so we can surface per-run overrides.
        // Empty when the issuer isn't in a DC run — then only conf/defaults show.
        Player* leader = DcLeaderSignal::FindLeaderTank(issuer);
        ObjectGuid const runOwner = leader ? leader->GetGUID() : ObjectGuid::Empty;

        handler->SendSysMessage(
            "DungeonClear config (effective values; * = addon override, H = heroic default):");
        for (DcSettingDef const& d : kDcSettings)
        {
            // confVal reads with no owner, so it never picks up the heroic layer:
            // it is the "what this would be outside the run" baseline both markers
            // are shown against. effVal is what the run is actually using.
            double const confVal = DcSettings::GetEffectiveRaw(ObjectGuid::Empty, d);
            double const effVal  = DcSettings::GetEffectiveRaw(runOwner, d);
            bool const overridden =
                !runOwner.IsEmpty() && DcSettings::HasOverride(runOwner, d.key);

            std::string line;
            if (overridden)
                line = Acore::StringFormat("  * DungeonClear.{} = {} (conf {})",
                                           d.key, FormatDcValue(d, effVal),
                                           FormatDcValue(d, confVal));
            else if (effVal != confVal)
                // Not overridden but not the conf value either: the run is heroic
                // and this row carries a heroic default. Without the marker the
                // number looks like the conf line is being ignored.
                line = Acore::StringFormat("  H DungeonClear.{} = {} (normal {})",
                                           d.key, FormatDcValue(d, effVal),
                                           FormatDcValue(d, confVal));
            else
                line = Acore::StringFormat("    DungeonClear.{} = {}",
                                           d.key, FormatDcValue(d, confVal));
            handler->SendSysMessage(line);
        }
        return true;
    }

    // Spectator camera toggle. Acts on the ISSUER directly (session plumbing,
    // not bot behavior) — it must NOT go through DispatchToTankBots or the
    // action pipeline: the issuer may not even be the tank, and the camera
    // belongs to their session alone. See Util/DcSpectator.h.
    //
    // Bare `.dc spectate` is the free-flying camera; `.dc spectate follow
    // [name]` rides a bot instead. From a live follow camera (which is what
    // `.dc test watch` leaves you in) bare `.dc spectate` steps INTO the free
    // camera at the bot you were watching rather than ending the camera — press
    // it again to stop. Neither needs a group — that gate lives only
    // in the addon's party-channel transport, which is why a GM watching from
    // outside the party has to type the command.
    bool HandleSpectate(ChatHandler* handler, Optional<std::string> param)
    {
        if (DcDisabledNotice(handler))
            return true;

        Player* issuer = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        if (!issuer)
        {
            handler->SendSysMessage("This command must be used in-game.");
            return true;
        }

        std::string arg = param ? *param : "";
        std::string sub;
        std::string name;
        {
            std::istringstream in(arg);
            in >> sub >> name;
        }
        std::transform(sub.begin(), sub.end(), sub.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        std::string whyNot;

        // Seat selection. `next`/`prev` walk every bot in the instance, not just
        // tanks — one key to start watching and to move down the party.
        if (sub == "next" || sub == "n")
        {
            if (!DcSpectator::CycleFollow(issuer, +1, &whyNot))
                handler->SendSysMessage(whyNot);
            return true;
        }
        if (sub == "prev" || sub == "previous" || sub == "p")
        {
            if (!DcSpectator::CycleFollow(issuer, -1, &whyNot))
                handler->SendSysMessage(whyNot);
            return true;
        }
        if (sub == "list" || sub == "who")
        {
            handler->SendSysMessage(DcSpectator::RosterText(issuer));
            return true;
        }

        if (sub == "follow")
        {
            // Named seat: switch to it, whether or not a camera is already up.
            // Bare `follow` stays a toggle — that is how you turn the camera off.
            if (!name.empty())
            {
                Player* target = DcSpectator::FindWatchableByName(issuer, name);
                if (!target)
                {
                    handler->PSendSysMessage(
                        "No watchable bot matching '{}' here. Try `.dc spectate list`.", name);
                    return true;
                }
                if (!DcSpectator::SeatFollow(issuer, target, &whyNot))
                    handler->SendSysMessage(whyNot);
                return true;
            }

            if (!DcSpectator::ToggleFollow(issuer, nullptr, &whyNot))
                handler->SendSysMessage(whyNot);
            return true;
        }

        if (!sub.empty() && sub != "free")
        {
            handler->SendSysMessage(
                "Usage: .dc spectate [follow [name] | next | prev | list]");
            return true;
        }

        if (!DcSpectator::Toggle(issuer, &whyNot))
            handler->SendSysMessage(whyNot);
        return true;
    }

    // --- `.dc test watch` instance-bind bookkeeping --------------------------
    //
    // Entering a run's instance binds the watcher to it (see HandleTestWatch),
    // and that bind outlives the run. Remember the ones WE made so the next
    // watch — and `watch off` — can release exactly those and never a lockout
    // the human earned themselves.
    //
    // World thread only: every writer is a chat command handler. Entries are
    // keyed by GUID and released on the next watch, so a watcher who logs out
    // mid-run leaves at most one stale row, which the next hop clears (an
    // unbind of a bind that no longer exists is a no-op).
    std::unordered_map<ObjectGuid, std::vector<DcWatchHop::Bind>> g_watchBinds;

    std::vector<DcWatchHop::Bind> HeldWatchBinds(Player* gm)
    {
        auto it = g_watchBinds.find(gm->GetGUID());
        return it == g_watchBinds.end() ? std::vector<DcWatchHop::Bind>() : it->second;
    }

    void ReleaseWatchBinds(Player* gm, std::vector<DcWatchHop::Bind> const& binds)
    {
        if (binds.empty())
            return;

        auto& held = g_watchBinds[gm->GetGUID()];
        for (DcWatchHop::Bind const& b : binds)
        {
            sInstanceSaveMgr->PlayerUnbindInstance(gm->GetGUID(), b.mapId,
                                                   Difficulty(b.difficulty), true, gm);
            held.erase(std::remove_if(held.begin(), held.end(),
                                      [&b](DcWatchHop::Bind const& h)
                                      {
                                          return h.mapId == b.mapId &&
                                                 h.difficulty == b.difficulty &&
                                                 h.instanceId == b.instanceId;
                                      }),
                       held.end());
        }

        if (held.empty())
            g_watchBinds.erase(gm->GetGUID());
    }
}

class dungeon_clear_command_script : public CommandScript
{
public:
    dungeon_clear_command_script() : CommandScript("dungeon_clear_command_script") {}

    ChatCommandTable GetCommands() const override
    {
        // Console::Yes across `.dc test`: a console (or dashboard screen-
        // bridge) start resolves its issuing GM to the headless driver
        // character — see DcTestDriver and ResolveTestIssuer.
        static ChatCommandTable dcTestPlanTable =
        {
            { "start",  HandleTestPlanStart,  SEC_GAMEMASTER, Console::Yes },
            { "status", HandleTestPlanStatus, SEC_GAMEMASTER, Console::Yes },
            { "stop",   HandleTestPlanStop,   SEC_GAMEMASTER, Console::Yes },
            { "edit",   HandleTestPlanEdit,   SEC_GAMEMASTER, Console::Yes },
            { "pause",  HandleTestPlanPause,  SEC_GAMEMASTER, Console::Yes },
            { "resume", HandleTestPlanResume, SEC_GAMEMASTER, Console::Yes },
        };
        static ChatCommandTable dcTestTable =
        {
            { "start",  HandleTestStart,  SEC_GAMEMASTER, Console::Yes },
            { "status", HandleTestStatus, SEC_GAMEMASTER, Console::Yes },
            { "stop",   HandleTestStop,   SEC_GAMEMASTER, Console::Yes },
            { "list",   HandleTestList,   SEC_GAMEMASTER, Console::Yes },
            { "gear",   HandleTestGear,   SEC_GAMEMASTER, Console::Yes },
            // Console::No — a camera needs a session to attach to.
            { "watch",  HandleTestWatch,  SEC_GAMEMASTER, Console::No },
            { "plan",   dcTestPlanTable },
        };
        // `.dc lab` — the Pull Lab (src/Lab): scripted pull scenarios run in
        // warm parties and scored by the ten oracles. Console::Yes like `.dc
        // test`: a console start issues through the headless driver.
        static ChatCommandTable dcLabTable =
        {
            { "list",   HandleLabList,   SEC_GAMEMASTER, Console::Yes },
            { "show",   HandleLabShow,   SEC_GAMEMASTER, Console::Yes },
            { "run",    HandleLabRun,    SEC_GAMEMASTER, Console::Yes },
            { "batch",  HandleLabBatch,  SEC_GAMEMASTER, Console::Yes },
            { "status", HandleLabStatus, SEC_GAMEMASTER, Console::Yes },
            { "stop",   HandleLabStop,   SEC_GAMEMASTER, Console::Yes },
        };
        // `.dc dungeonqueuefill` — the RDF instant fill. Named in full rather
        // than abbreviated because the battleground counterpart
        // (`.dc bgqueuefill`, below) is a separate feature with its own
        // switch, and the two must never have to be disambiguated.
        static ChatCommandTable dcQueueFillTable =
        {
            { "status", HandleQueueFillStatus, SEC_GAMEMASTER, Console::Yes },
            { "cancel", HandleQueueFillCancel, SEC_GAMEMASTER, Console::Yes },
            { "test",   HandleQueueFillTest,   SEC_GAMEMASTER, Console::Yes },
        };
        // `.dc bgqueuefill` — the battleground instant fill.
        static ChatCommandTable dcBgQueueFillTable =
        {
            { "status", HandleBgQueueFillStatus, SEC_GAMEMASTER, Console::Yes },
            { "cancel", HandleBgQueueFillCancel, SEC_GAMEMASTER, Console::Yes },
            { "test",   HandleBgQueueFillTest,   SEC_GAMEMASTER, Console::Yes },
        };
        static ChatCommandTable dcTable =
        {
            { "on",     HandleOn,     SEC_PLAYER, Console::No },
            { "off",    HandleOff,    SEC_PLAYER, Console::No },
            { "skip",   HandleSkip,   SEC_PLAYER, Console::No },
            { "pause",  HandlePause,  SEC_PLAYER, Console::No },
            { "pull",   HandlePull,   SEC_PLAYER, Console::No },
            { "status", HandleStatus, SEC_PLAYER, Console::No },
            { "bosses", HandleBosses, SEC_PLAYER, Console::No },
            { "go",     HandleGo,     SEC_PLAYER, Console::No },
            { "wing",   HandleWing,   SEC_PLAYER, Console::No },
            { "config", HandleConfig, SEC_PLAYER, Console::No },
            { "spectate", HandleSpectate, SEC_PLAYER, Console::No },
            { "start",  HandleStart,  SEC_GAMEMASTER, Console::Yes },
            { "stop",   HandleStop,   SEC_GAMEMASTER, Console::Yes },
            { "cleared", HandleCleared, SEC_GAMEMASTER, Console::Yes },
            { "wiped", HandleWiped, SEC_GAMEMASTER, Console::Yes },
            { "section", HandleSection, SEC_GAMEMASTER, Console::Yes },
            { "sections", HandleSections, SEC_GAMEMASTER, Console::Yes },
            { "state", HandleState, SEC_GAMEMASTER, Console::Yes },
            { "test",   dcTestTable },
            { "lab",    dcLabTable },
            { "dungeonqueuefill", dcQueueFillTable },
            { "bgqueuefill", dcBgQueueFillTable },
        };
        static ChatCommandTable root = { { "dc", dcTable } };
        return root;
    }

    // `.dc on [wing]` — the optional wing (lbrs / ubrs, brd-db / brd-uc) picks the
    // half of a map whose wings are chosen per run (Blackrock Spire/Depths).
    // `.dc wing [wing]` shows or changes it without toggling the run.
    static bool HandleOn(ChatHandler* handler, Optional<std::string> wing) { return RunDcCommand(handler, "dc on", wing ? *wing : ""); }
    static bool HandleOff(ChatHandler* handler)    { return RunDcCommand(handler, "dc off"); }
    static bool HandleSkip(ChatHandler* handler)   { return RunDcCommand(handler, "dc skip"); }
    static bool HandlePause(ChatHandler* handler)  { return RunDcCommand(handler, "dc pause"); }
    static bool HandlePull(ChatHandler* handler, Optional<std::string> param) { return RunDcCommand(handler, "dc pull", param ? *param : ""); }
    static bool HandleStatus(ChatHandler* handler, Optional<std::string> param) { return RunDcCommand(handler, "dc status", param ? *param : ""); }
    static bool HandleBosses(ChatHandler* handler, Optional<std::string> param) { return RunDcCommand(handler, "dc bosses", param ? *param : ""); }
    static bool HandleGo(ChatHandler* handler, Tail targetBoss) { return RunDcCommand(handler, "dc go", std::string(targetBoss)); }
    static bool HandleWing(ChatHandler* handler, Optional<std::string> wing) { return RunDcCommand(handler, "dc wing", wing ? *wing : ""); }

    // `.dc start <bot> [wing]` (console or GM, dungeons WD1b): starts the run of
    // an existing party of bots, as a member's `dc on` would, from outside the
    // instance or inside. The `dc on` goes to the party's leading tank with the
    // console source and no owner, which IsAuthorized accepts only for a party of
    // bots alone. One reply line, `DCSTART <bot>: ok ...` or `... refused: why`.
    static bool HandleStart(ChatHandler* handler, std::string botName, Optional<std::string> wing)
    {
        auto reply = [handler, &botName](std::string const& text)
        {
            handler->SendSysMessage("DCSTART " + botName + ": " + text);
            return true;
        };
        if (!DcModule::IsEnabled())
            return reply("refused: DungeonClear.Enable is off");
        Player* const bot = ObjectAccessor::FindPlayerByName(botName, false);
        if (!bot || !bot->IsInWorld())
            return reply("refused: not online");
        if (!GET_PLAYERBOT_AI(bot) || DcPlayerbotCompat::IsSelfBot(bot))
            return reply("refused: not a bot");
        return reply(DcActionShared::StartPartyRun(bot, wing ? *wing : "").text);
    }

    // `.dc stop <bot>` (console or GM, test only, dungeons-2 WE1): the `dc off` a member of the party would type,
    // for a party of bots alone (the chat command needs a player in the party). The `dc off` goes to the party's
    // leading tank with the console source, which IsAuthorized accepts only for a party of bots alone, and the run
    // ends `end abandoned dc_off`. One reply line, `DCSTOP <bot>: ok, leader=X` or `... refused: why`.
    static bool HandleStop(ChatHandler* handler, std::string botName)
    {
        auto reply = [handler, &botName](std::string const& text)
        {
            handler->SendSysMessage("DCSTOP " + botName + ": " + text);
            return true;
        };
        if (!DcModule::IsEnabled())
            return reply("refused: DungeonClear.Enable is off");
        Player* const bot = ObjectAccessor::FindPlayerByName(botName, false);
        if (!bot || !bot->IsInWorld())
            return reply("refused: not online");
        if (!GET_PLAYERBOT_AI(bot) || DcPlayerbotCompat::IsSelfBot(bot))
            return reply("refused: not a bot");
        if (!bot->GetGroup() || !DcActionShared::IsAllBotParty(bot))
            return reply("refused: not in a party of bots alone");
        Player* const leader = DcLeaderSignal::FindLeaderTank(bot);
        PlayerbotAI* const leaderAI = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
        if (!leaderAI)
            return reply("refused: no living tank bot of the party on its map");
        if (!DcRun::Of(leaderAI).enabled)
            return reply("refused: no run of " + leader->GetName() + " is running");
        leaderAI->DoSpecificAction("dc off", Event(DcActionShared::kConsoleStartSource, "", nullptr), true);
        if (DcRun::Of(leaderAI).enabled)
            return reply("refused: dc off did not end the run (its reason is in DungeonClear.log), leader=" +
                         leader->GetName());
        return reply("ok, leader=" + leader->GetName());
    }

    // `.dc cleared <bot>` (console or GM, test only, dungeons WD3a): marks every
    // entry of the running run's roster reached, as the objective latch does
    // (ClearedAnchors), so the run's own end follows: the all-cleared trigger, the
    // `end done` row, the members' way out. The completed-encounter mask the
    // driver reads cannot be set from outside. A party of bots, or a dungeon
    // purpose's party with a person (groups-3 GC18). One reply
    // line, `DCCLEARED <bot>: ok ...` or `... refused: why`. With `<before>`
    // (dungeons WD9d) only the entries of a lower encounter index, bosses and
    // objectives alike: a test starts the run at a later point, which the
    // driver's own steps then pass; `<before> objectives` also the objectives at
    // <before>, so the boss they precede is next.
    static bool HandleCleared(ChatHandler* handler, std::string botName, Optional<uint32> before,
                              Optional<std::string> also)
    {
        auto reply = [handler, &botName](std::string const& text)
        {
            handler->SendSysMessage("DCCLEARED " + botName + ": " + text);
            return true;
        };
        if (!DcModule::IsEnabled())
            return reply("refused: DungeonClear.Enable is off");
        Player* const bot = ObjectAccessor::FindPlayerByName(botName, false);
        if (!bot || !bot->IsInWorld())
            return reply("refused: not online");
        if (!GET_PLAYERBOT_AI(bot) || DcPlayerbotCompat::IsSelfBot(bot))
            return reply("refused: not a bot");
        if (!DcActionShared::IsAllBotParty(bot) && !DcActionShared::IsPersonsDungeon(bot))
            return reply("refused: neither in a party of bots alone nor in a person's dungeon party");
        Player* const owner = DcLeaderSignal::FindRunOwner(bot);
        PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
        if (!ownerAI || !DcRun::Of(ownerAI).enabled)
            return reply("refused: no run going in the party");
        AiObjectContext* const ctx = ownerAI->GetAiObjectContext();
        std::vector<DungeonBossInfo> const& roster =
            ctx->GetValue<std::vector<DungeonBossInfo>>(DcKey::DungeonBosses)->Get();
        if (roster.empty())
            return reply("refused: the run has no roster yet");
        std::unordered_set<uint32>& cleared = ctx->GetValue<std::unordered_set<uint32>&>(DcKey::ClearedAnchors)->Get();
        size_t marked = 0;
        // `objectives`: the objectives that share section <before> too, so the boss they precede is the next target
        bool const objectives = before && also && *also == "objectives";
        for (DungeonBossInfo const& entry : roster)
        {
            if (before && entry.encounterIndex >= *before &&
                !(objectives && entry.encounterIndex == *before && entry.kind == DungeonAnchorKind::Objective))
                continue;
            cleared.insert(entry.entry);
            ++marked;
        }
        // The next target is computed anew at once, so what a test does next (a wipe) meets the new one
        auto* const next = ctx->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss);
        next->Reset();
        next->Get();
        return reply("ok, " + std::to_string(marked) + " roster entries marked cleared, owner=" + owner->GetName() +
                     " map=" + std::to_string(owner->GetMapId()));
    }

    // `.dc wiped <bot> <n>` (console or GM, test only, dungeons-5 DN7): the running run has counted n wipes at the
    // place it stands (bosses down, as the wipe's own judging reads it), so a test starts at a later wipe. A party of
    // bots, or a person's dungeon party. One reply line, `DCWIPED <bot>: ok ...` or `... refused: why`.
    static bool HandleWiped(ChatHandler* handler, std::string botName, uint32 wipes)
    {
        auto reply = [handler, &botName](std::string const& text)
        {
            handler->SendSysMessage("DCWIPED " + botName + ": " + text);
            return true;
        };
        if (!DcModule::IsEnabled())
            return reply("refused: DungeonClear.Enable is off");
        Player* const bot = ObjectAccessor::FindPlayerByName(botName, false);
        if (!bot || !bot->IsInWorld())
            return reply("refused: not online");
        if (!GET_PLAYERBOT_AI(bot) || DcPlayerbotCompat::IsSelfBot(bot))
            return reply("refused: not a bot");
        if (!DcActionShared::IsAllBotParty(bot) && !DcActionShared::IsPersonsDungeon(bot))
            return reply("refused: neither in a party of bots alone nor in a person's dungeon party");
        Player* const owner = DcLeaderSignal::FindRunOwner(bot);
        PlayerbotAI* const ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
        if (!ownerAI || !DcRun::Of(ownerAI).enabled)
            return reply("refused: no run going in the party");
        DcWipeRules::Count& count = DcRun::Of(ownerAI).wipeCount;
        count.point = DcActionShared::RunPoint(owner, owner->GetMap());
        count.wipes = wipes;
        return reply("ok, " + std::to_string(wipes) + " wipes at point " + std::to_string(count.point) +
                     ", owner=" + owner->GetName());
    }

    // `.dc section <bot> <k> [wing]` (console or GM, test only, dungeons WD30): starts the bot's party of bots at
    // section k of its instance (as `dc sections` numbers them; wing: an isolated wing's token), with sections 1..k-1
    // left as a party that cleared them would leave them, then the run (Util/DcSectionStart.h). Every member must
    // stand in the instance and no run may be going. One reply line, `DCSECTIONSTART <bot>: ok, section k/n: b
    // bosses credited, m steps completed, c creatures removed; doors=D events=<ids> map=M instance=I` or `...
    // refused: why`; the party starts after the settle (DcSectionStartRules.h), DungeonClear.log names it.
    static bool HandleSection(ChatHandler* handler, std::string botName, uint32 section, Optional<std::string> wing)
    {
        auto reply = [handler, &botName](std::string const& text)
        {
            handler->SendSysMessage("DCSECTIONSTART " + botName + ": " + text);
            return true;
        };
        if (!DcModule::IsEnabled())
            return reply("refused: DungeonClear.Enable is off");
        Player* const bot = ObjectAccessor::FindPlayerByName(botName, false);
        if (!bot || !bot->IsInWorld())
            return reply("refused: not online");
        if (!GET_PLAYERBOT_AI(bot) || DcPlayerbotCompat::IsSelfBot(bot))
            return reply("refused: not a bot");
        if (!bot->GetGroup() || !DcActionShared::IsAllBotParty(bot))
            return reply("refused: not in a party of bots alone");
        return reply(DcSectionStart::Begin(bot, section, wing ? *wing : ""));
    }

    // `.dc state <bot> <tag>` (console or GM, test only, dungeons WD32): one `DCSTATE <tag> <bot> ...` line of the
    // bot's instance (DcSectionStart::State), for the hub's diff of a section fixture against a real clear.
    static bool HandleState(ChatHandler* handler, std::string botName, std::string tag)
    {
        Player* const bot = ObjectAccessor::FindPlayerByName(botName, false);
        if (!bot || !bot->IsInWorld())
        {
            handler->SendSysMessage("DCSTATE " + tag + " " + botName + ": refused: not online");
            return true;
        }
        handler->SendSysMessage(DcSectionStart::State(bot, tag));
        return true;
    }

    // `.dc sections <map|all> [wing]` (console or GM, dungeons WD29): a run's sections (Util/DcSectionRules.h),
    // so a reader can check the partition and WD31 can generate one party per section. The roster is the bot-less
    // one at normal difficulty: the roster patches and an isolated wing's filter apply; the per-team faction rules,
    // the pooled bosses' live anchoring and the navmesh snap need a bot or an instance and are left out. `all` lists
    // every offered catalogue row; a map with isolated wings and no wing given lists each wing. The creatures are
    // the map's normal-difficulty spawns; on an isolated wing they are all assigned among that wing's sections.
    // Lines (machine-readable; a list is `-` when empty):
    //   DCSECTION <map> <wing|-> <k>/<n> boss=<entry>[+<entry>..] row=boss|none start=x,y,z anchors=<entries>
    //     bosses=<entries before> latches=<anchors before> events=<event ids before> creatures=<N>
    //     fixture=ok|refused: <why>  (last: whether `dc section` can start there, DcSectionStartRules; the game-side
    //     refusal of a summoned boss on a boss-state map needs an instance and is not shown)
    //   DCSECTIONS <map> <wing|->: <n> sections, <m> spawns, conditional=<event ids> skipped=<entries>
    // row=none: the section's end sets no kill bit, so no `boss` row and no `section` row can mark it passed.
    // conditional: the map's conditional scripted events, which have no place in the order.
    static bool HandleSections(ChatHandler* handler, std::string mapArg, Optional<std::string> wingArg)
    {
        struct Request
        {
            uint32 mapId = 0;
            std::string wing;
            bool haveArrival = false;
            DcSectionRules::Pos arrival;
        };
        std::shared_ptr<DungeonCatalog::Catalogue const> const catalogue = DungeonCatalog::Current();
        std::vector<Request> asked;
        if (mapArg == "all")
        {
            if (!catalogue)
            {
                handler->SendSysMessage("DCSECTIONS refused: the dungeon catalogue is not loaded");
                return true;
            }
            for (DungeonCatalog::Entry const& entry : catalogue->entries)
                if (entry.row.offered)
                    asked.push_back({entry.mapId, entry.row.wing, true,
                                     {entry.insideX, entry.insideY, entry.insideZ}});
        }
        else
        {
            uint32 const mapId = static_cast<uint32>(std::strtoul(mapArg.c_str(), nullptr, 10));
            if (!mapId)
            {
                handler->SendSysMessage("DCSECTIONS refused: <map> is a map id or `all`");
                return true;
            }
            Request request{mapId, wingArg ? *wingArg : "", false, {}};
            // The entrance's arrival point: the catalogue row of that map and wing, else any row of the map.
            if (catalogue)
                for (DungeonCatalog::Entry const& entry : catalogue->entries)
                {
                    if (entry.mapId != mapId || (request.haveArrival && entry.row.wing != request.wing))
                        continue;
                    request.haveArrival = true;
                    request.arrival = {entry.insideX, entry.insideY, entry.insideZ};
                    if (entry.row.wing == request.wing)
                        break;
                }
            asked.push_back(request);
        }

        // A map with isolated wings and no wing given: each wing. Each (map, wing) once.
        std::vector<Request> requests;
        auto const seen = [&requests](uint32 mapId, std::string const& wing)
        {
            for (Request const& r : requests)
                if (r.mapId == mapId && r.wing == wing)
                    return true;
            return false;
        };
        for (Request const& request : asked)
        {
            DungeonWingLayout const* const layout = DungeonWingRegistry::Get(request.mapId);
            if (request.wing.empty() && layout && layout->isolated)
            {
                for (DungeonWing const& wing : layout->wings)
                    if (!seen(request.mapId, wing.token))
                    {
                        Request each = request;
                        each.wing = wing.token;
                        requests.push_back(each);
                    }
            }
            else if (!seen(request.mapId, request.wing))
                requests.push_back(request);
        }

        // The asked maps' normal-difficulty creature spawns, in one pass.
        std::unordered_map<uint32, std::vector<DcSectionRules::Pos>> spawns;
        for (Request const& request : requests)
            spawns[request.mapId];
        for (auto const& kv : sObjectMgr->GetAllCreatureData())
        {
            CreatureData const& data = kv.second;
            auto const found = spawns.find(data.mapid);
            if (found == spawns.end() || !DungeonClear::SpawnEntry(data))
                continue;
            if (data.spawnMask && !(data.spawnMask & (1u << DUNGEON_DIFFICULTY_NORMAL)))
                continue;
            found->second.push_back({data.posX, data.posY, data.posZ});
        }

        auto const join = [](std::vector<uint32> const& list)
        {
            if (list.empty())
                return std::string("-");
            std::string text;
            for (uint32 const value : list)
                text += (text.empty() ? "" : ",") + std::to_string(value);
            return text;
        };

        for (Request const& request : requests)
        {
            uint32 const mapId = request.mapId;
            std::string const wingLabel = request.wing.empty() ? "-" : request.wing;
            std::string refusal;
            DcSectionRules::Model const model =
                DcSectionStart::BotlessModel(mapId, request.wing, request.haveArrival, request.arrival, refusal);
            if (!refusal.empty())
            {
                handler->SendSysMessage("DCSECTIONS " + std::to_string(mapId) + " " + wingLabel + ": refused: " +
                                        refusal);
                continue;
            }
            std::vector<uint32> creatures(model.sections.size() + 1, 0);
            std::vector<DcSectionRules::Pos> const& mapSpawns = spawns[mapId];
            for (DcSectionRules::Pos const& at : mapSpawns)
                ++creatures[model.SectionOfSpawn(at.x, at.y, at.z)];

            size_t const count = model.sections.size();
            std::vector<DcSectionStartRules::Event> const events = DcSectionStart::Events(mapId, model);
            for (DcSectionRules::Section const& section : model.sections)
            {
                std::string const fixture = DcSectionStartRules::PlanFor(model, section.number, events).refusal;
                std::string bosses;
                for (DcSectionRules::Point const& boss : section.bosses)
                    bosses += (bosses.empty() ? "" : "+") + std::to_string(boss.entry);
                std::vector<uint32> anchors;
                for (DcSectionRules::Point const& anchor : section.anchors)
                    anchors.push_back(anchor.entry);
                handler->SendSysMessage(Acore::StringFormat(
                    "DCSECTION {} {} {}/{} boss={} row={} start={:.1f},{:.1f},{:.1f} anchors={} bosses={} "
                    "latches={} events={} creatures={} fixture={}",
                    mapId, wingLabel, section.number, count, bosses, section.credited ? "boss" : "none",
                    section.start.x, section.start.y, section.start.z, join(anchors), join(section.bossesBefore),
                    join(section.latchesBefore), join(section.eventsBefore), creatures[section.number],
                    fixture.empty() ? "ok" : "refused: " + fixture));
            }

            std::vector<uint32> conditional;
            for (DungeonEvent const* event : DungeonEventRegistry::Conditional(mapId, DcDiffKey::Dungeon(0)))
                if (event)
                    conditional.push_back(event->id);
            handler->SendSysMessage(Acore::StringFormat(
                "DCSECTIONS {} {}: {} sections, {} spawns, conditional={} skipped={}{}", mapId, wingLabel, count,
                mapSpawns.size(), join(conditional), join(model.skipped),
                request.haveArrival ? "" : " arrival=entrance-trigger"));
        }
        return true;
    }

    // --- `.dc test` — the automated test-run harness ------------------------
    // These act on DcTestRunManager directly (never DispatchToTankBots: the
    // whole point is that the GM is NOT in the bot party).

    // The issuing GM for a start: the in-game player when there is one, else
    // the headless driver (console / dashboard path). nullptr with a pending
    // message sent when the driver is still logging in — the caller retries.
    static Player* ResolveTestIssuer(ChatHandler* handler)
    {
        if (Player* issuer = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr)
            return issuer;

        std::string whyPending;
        if (DcTestDriver::EnsureOnline(&whyPending))
            return DcTestDriver::Get();
        handler->SendSysMessage(whyPending);
        return nullptr;
    }

    // `.dc test start <dungeon> [heroic] [level=N] [seed=N] [ilvl=N|none]
    // [quality=rare|epic|…]` — random comp drawn from the addclass pool;
    // dungeon is a registry token (`.dc test list`) or a mapId. ilvl/quality cap
    // the gear the bots are rolled with, defaulting to the Playerbots.AutoGear*
    // conf values; `.dc test gear <dungeon>` lists the ceilings worth using for
    // a given dungeon.
    //
    // `.dc test start <dungeon> party=Tank,Heal,D1,D2,D3 [heroic]` — a hand-picked
    // party of REAL player characters instead (roles positional). level=, seed=
    // and the gear options are all meaningless there: the level comes from the
    // characters, the roster is the comp, and real characters are never re-geared.
    static bool HandleTestStart(ChatHandler* handler, Tail args)
    {
        if (DcDisabledNotice(handler))
            return true;

        Player* issuer = ResolveTestIssuer(handler);
        if (!issuer)
            return true;

        static constexpr char const* kUsage =
            "Usage: .dc test start <dungeon> [heroic] [section=K] [size=N|10|25] [level=N] [seed=N] "
            "[ilvl=N|none] [quality=normal|uncommon|rare|epic|legendary] [knows=all|none] [buffs=0|1] "
            "[trace=1]\n"
            "   or: .dc test start <dungeon> party=Tank,Heal,Dps1,Dps2,... [heroic] [knows=all|none] [buffs=0|1] "
            "[trace=1]";

        std::string token;
        std::string party;
        uint32 level = 0;
        uint32 seed = 0;  // 0 = roll a random comp; seed=N replays a specific one
        uint32 size = 0;  // 0 = classic 5-man; size=N (or bare 10/25) fields a raid comp
        uint32 section = 0;  // 0 = the whole map; section=K (`.dc sections <map>`) runs that section alone
        DcTestGearTiers::Spec gear;
        bool heroic = false;
        bool trace = false;  // Pull Lab trace + oracles (lab_traces/<runId>.jsonl)
        std::optional<bool> knows;  // what the bots know of the encounters; none: the book decides
        bool buffs = false;  // simulated flask and food effects
        std::istringstream in{std::string(args)};
        std::string word;
        while (in >> word)
        {
            if (word.rfind("level=", 0) == 0)
                level = static_cast<uint32>(std::strtoul(word.c_str() + 6, nullptr, 10));
            else if (word.rfind("seed=", 0) == 0)
                seed = static_cast<uint32>(std::strtoul(word.c_str() + 5, nullptr, 10));
            else if (word.rfind("ilvl=", 0) == 0)
            {
                bool ok = false;
                gear.ilvl = DcTestGearTiers::ParseIlvl(word.substr(5), &ok);
                if (!ok)
                {
                    handler->SendSysMessage("ilvl must be 1-400, or 'none' for no limit.");
                    return true;
                }
            }
            else if (word.rfind("quality=", 0) == 0)
            {
                gear.quality = DcTestGearTiers::ParseQuality(word.substr(8));
                if (gear.quality == 0)
                {
                    handler->SendSysMessage(
                        "quality must be normal|uncommon|rare|epic|legendary (or 1-5).");
                    return true;
                }
            }
            else if (word.rfind("party=", 0) == 0)
                party = word.substr(6);
            else if (word.rfind("size=", 0) == 0)
                size = static_cast<uint32>(std::strtoul(word.c_str() + 5, nullptr, 10));
            else if (word.rfind("section=", 0) == 0)
            {
                section = DcSectionStartRules::ParseSection(word.substr(8));
                if (!section)
                {
                    handler->SendSysMessage("section must be a whole number of 1 or more (.dc sections <map>).");
                    return true;
                }
            }
            else if (word == "heroic")
                heroic = true;
            else if (word == "knows=all" || word == "knows=none")
                knows = word == "knows=all";
            else if (word == "buffs=0" || word == "buffs=1")
                buffs = word == "buffs=1";
            else if (word.rfind("trace=", 0) == 0)
                trace = word.substr(6) == "1" || word.substr(6) == "on";
            else if (token.empty())
                token = word;
            // Raid-size presets: a bare 10/25 AFTER the dungeon token reads as
            // size (`.dc test start mc 25`). Before the token a bare number is
            // still a mapId, so the shorthand can never eat one.
            else if (word == "10" || word == "25")
                size = static_cast<uint32>(std::strtoul(word.c_str(), nullptr, 10));
            else
            {
                handler->SendSysMessage(kUsage);
                return true;
            }
        }
        if (token.empty())
        {
            handler->SendSysMessage(kUsage);
            return true;
        }

        std::string msg;
        std::string runId;
        if (!party.empty())
        {
            // Reject rather than silently ignore: somebody passing level= with a
            // roster believes it will be applied, and applying it would mean
            // relevelling their character.
            if (level || seed || size || section || !gear.IsDefault())
            {
                handler->SendSysMessage(
                    "level=, seed=, size=, section= and ilvl=/quality= do not apply to party= runs: the level "
                    "comes from the characters (they are never relevelled or re-geared) and the "
                    "roster is the comp (its length is the size).");
                return true;
            }
            DcTestRunManager::Instance().StartRoster(issuer, token, party, heroic, &msg, "", nullptr, &runId);
        }
        else
        {
            if (size && (size < 2 || size > 40))
            {
                handler->SendSysMessage("size must be 2-40 (presets 10/25).");
                return true;
            }
            DcTestRunManager::Instance().Start(issuer, token, level, seed, heroic, gear, &msg,
                                               "", nullptr, &runId, size, section);
        }
        if (trace && !runId.empty() && DcTestRunManager::Instance().EnableTrace(runId))
            msg += " [trace armed: oracles scored at teardown]";
        if (knows && !runId.empty() && DcTestRunManager::Instance().SetKnows(runId, *knows))
            msg += *knows ? " [knows=all]" : " [knows=none]";
        if (buffs && !runId.empty() && DcTestRunManager::Instance().SetBuffs(runId))
            msg += " [buffs=1]";
        handler->SendSysMessage(msg);
        return true;
    }

    // --- `.dc lab` ------------------------------------------------------------

    static bool HandleLabList(ChatHandler* handler, Optional<std::string> glob)
    {
        std::vector<std::string> const ids = DcLabManager::Instance().ListIds(glob ? *glob : "");
        if (ids.empty())
        {
            handler->SendSysMessage("No lab scenarios" + (glob ? " matching '" + *glob + "'" : std::string()) +
                                    " (lab/scenarios; DC_LAB_DIR overrides the location).");
            return true;
        }
        handler->SendSysMessage(std::to_string(ids.size()) + " lab scenario(s):");
        for (std::string const& id : ids)
        {
            DcLabScenario::Scenario s;
            std::string err;
            if (DcLabManager::Instance().Load(id, s, &err))
                handler->SendSysMessage("  " + id + (s.knownFailure.empty() ? "" : " [" + s.knownFailure + "]") +
                                        " — " + s.about);
            else
                handler->SendSysMessage("  " + id + " — LOAD ERROR: " + err);
        }
        return true;
    }

    static bool HandleLabShow(ChatHandler* handler, std::string id)
    {
        DcLabScenario::Scenario s;
        std::string err;
        if (!DcLabManager::Instance().Load(id, s, &err))
        {
            handler->SendSysMessage("lab scenario " + id + ": " + err);
            return true;
        }
        handler->SendSysMessage(id + ": " + s.about);
        handler->SendSysMessage(Acore::StringFormat(
            "  map {}{} {} objective={} start ({:.1f},{:.1f},{:.1f}) radius {:.0f} comp '{}' react {} timeout {}s",
            s.mapId, s.dungeon.empty() ? "" : " (" + s.dungeon + ")", s.heroic ? "heroic" : "normal", s.objective,
            s.start.x, s.start.y, s.start.z, s.radius, s.comp.empty() ? "random" : s.comp, s.react, s.timeoutS));
        std::string packs;
        for (auto const& [tag, ids] : s.packs)
            packs += (packs.empty() ? "" : ", ") + tag + "=" + std::to_string(ids.size());
        handler->SendSysMessage("  packs: " + (packs.empty() ? "-" : packs) + "  synthetic: " +
                                std::to_string(s.synthetic.size()) + "  injections: " +
                                std::to_string(s.injections.size()) +
                                (s.human.slot > 0 ? "  human slot " + std::to_string(s.human.slot) : ""));
        for (DcLabScenario::Injection const& inj : s.injections)
            handler->SendSysMessage("    inject " + inj.label);
        if (!s.knownFailure.empty())
            handler->SendSysMessage("  known failure: " + s.knownFailure);
        for (std::string const& w : s.warnings)
            handler->SendSysMessage("  warning: " + w);
        return true;
    }

    // Shared by run/batch: `<target> [seed=N] [repeat=N] [sweep=all|phases|events]`.
    static bool LabEnqueue(ChatHandler* handler, std::string const& args, bool glob)
    {
        if (DcDisabledNotice(handler))
            return true;
        std::istringstream in(args);
        std::string target, word, sweep;
        uint32 seed = 0, repeat = 1;
        while (in >> word)
        {
            if (word.rfind("seed=", 0) == 0)
                seed = static_cast<uint32>(std::strtoul(word.c_str() + 5, nullptr, 10));
            else if (word.rfind("repeat=", 0) == 0)
                repeat = static_cast<uint32>(std::strtoul(word.c_str() + 7, nullptr, 10));
            else if (word.rfind("sweep=", 0) == 0)
                sweep = word.substr(6);
            else if (target.empty())
                target = word;
            else
            {
                handler->SendSysMessage("Usage: .dc lab run <id> | .dc lab batch <glob>  [seed=N] [repeat=N] "
                                        "[sweep=all|phases|events]");
                return true;
            }
        }
        if (target.empty())
        {
            handler->SendSysMessage("Usage: .dc lab run <id> | .dc lab batch <glob>  [seed=N] [repeat=N] "
                                    "[sweep=all|phases|events]");
            return true;
        }
        Player* issuer = ResolveTestIssuer(handler);
        if (!issuer)
            return true;
        std::vector<std::string> ids;
        if (glob)
            ids = DcLabManager::Instance().ListIds(target);
        else
            ids.push_back(target);
        std::string msg;
        DcLabManager::Instance().Enqueue(issuer, ids, seed, repeat, sweep, &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    static bool HandleLabRun(ChatHandler* handler, Tail args) { return LabEnqueue(handler, std::string(args), false); }
    static bool HandleLabBatch(ChatHandler* handler, Tail args) { return LabEnqueue(handler, std::string(args), true); }

    static bool HandleLabStatus(ChatHandler* handler)
    {
        handler->SendSysMessage(DcLabManager::Instance().StatusText());
        return true;
    }

    static bool HandleLabStop(ChatHandler* handler)
    {
        std::string msg;
        DcLabManager::Instance().Stop(&msg);
        handler->SendSysMessage(msg);
        return true;
    }

    static bool HandleTestStatus(ChatHandler* handler)
    {
        if (DcDisabledNotice(handler))
            return true;

        handler->SendSysMessage(DcTestRunManager::Instance().StatusText());
        if (DcTestPlanManager::Instance().HasActivePlans())
            handler->SendSysMessage(DcTestPlanManager::Instance().StatusText());
        return true;
    }

    // --- `.dc dungeonqueuefill` — the RDF instant fill --------------------

    // `.dc dungeonqueuefill status` — the feature's on/off state and every
    // fill in flight with its stage. This is the whole diagnostic surface for
    // a subsystem that otherwise runs entirely behind a player's Find Group
    // click, so it prints even when the feature is off (saying so).
    static bool HandleQueueFillStatus(ChatHandler* handler)
    {
        if (DcDisabledNotice(handler))
            return true;

        handler->SendSysMessage(DcDungeonQueueFillManager::Instance().StatusText());
        return true;
    }

    // `.dc dungeonqueuefill cancel <player>` — force-release one fill. The
    // player keeps their place in the real queue.
    static bool HandleQueueFillCancel(ChatHandler* handler, Tail playerName)
    {
        if (DcDisabledNotice(handler))
            return true;

        std::string const name = std::string(playerName);
        if (name.empty())
        {
            handler->SendSysMessage("Usage: .dc dungeonqueuefill cancel <player>");
            return true;
        }

        std::string msg;
        DcDungeonQueueFillManager::Instance().Cancel(name, &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    // `.dc dungeonqueuefill test <player>` — open a fill for a player who is
    // ALREADY queued, without them having to re-click Find Group. This is the
    // command that makes live testing repeatable: the interesting cases (pool
    // contention, a re-queue straight after a dungeon, two fills at once) all
    // need the queue re-entered several times in a row.
    static bool HandleQueueFillTest(ChatHandler* handler, Tail playerName)
    {
        if (DcDisabledNotice(handler))
            return true;

        std::string const name = std::string(playerName);
        if (name.empty())
        {
            handler->SendSysMessage("Usage: .dc dungeonqueuefill test <player>");
            return true;
        }

        Player* const target = ObjectAccessor::FindPlayerByName(name, false);
        if (!target)
        {
            handler->PSendSysMessage("No player named '{}' is online.", name);
            return true;
        }

        std::string msg;
        DcDungeonQueueFillManager::Instance().ForceFill(target, &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    // --- `.dc bgqueuefill` — the battleground instant fill -----------------

    // `.dc bgqueuefill status` — on/off, every fill in flight with its stage
    // and per-side bot counts, deferred players, and released bots still
    // waiting for somebody else's match to end.
    static bool HandleBgQueueFillStatus(ChatHandler* handler)
    {
        if (DcDisabledNotice(handler))
            return true;

        handler->SendSysMessage(DcBgQueueFillManager::Instance().StatusText());
        return true;
    }

    // `.dc bgqueuefill cancel <player>` — force-release one fill. The player
    // keeps their place in the real queue (or their match, if they are in
    // one: bots in a match a real player is still playing stay until it ends).
    static bool HandleBgQueueFillCancel(ChatHandler* handler, Tail playerName)
    {
        if (DcDisabledNotice(handler))
            return true;

        std::string const name = std::string(playerName);
        if (name.empty())
        {
            handler->SendSysMessage("Usage: .dc bgqueuefill cancel <player>");
            return true;
        }

        std::string msg;
        DcBgQueueFillManager::Instance().Cancel(name, &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    // `.dc bgqueuefill test <player>` — open a fill for a player who is
    // ALREADY waiting in a battleground queue, without them re-queueing.
    static bool HandleBgQueueFillTest(ChatHandler* handler, Tail playerName)
    {
        if (DcDisabledNotice(handler))
            return true;

        std::string const name = std::string(playerName);
        if (name.empty())
        {
            handler->SendSysMessage("Usage: .dc bgqueuefill test <player>");
            return true;
        }

        Player* const target = ObjectAccessor::FindPlayerByName(name, false);
        if (!target)
        {
            handler->PSendSysMessage("No player named '{}' is online.", name);
            return true;
        }

        std::string msg;
        DcBgQueueFillManager::Instance().ForceFill(target, &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    // `.dc test stop [selector]` — bare = the single active run (errors listing
    // runs when >1 active); "all"; an exact runId; or a dungeon token (all its
    // runs). See DcTestRunSelect. "all" also stops every active plan first —
    // otherwise the plan scheduler would relaunch the runs it just aborted.
    static bool HandleTestStop(ChatHandler* handler, Tail selector)
    {
        if (DcDisabledNotice(handler))
            return true;

        if (std::string(selector) == "all" && DcTestPlanManager::Instance().HasActivePlans())
        {
            DcTestPlanManager::Instance().StopAll("stopped via .dc test stop all");
            handler->SendSysMessage("stopping all test plans");
        }
        std::string msg;
        DcTestRunManager::Instance().Stop(std::string(selector), &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    // `.dc test watch [selector]` — put the GM's camera on a running test.
    //
    // This is the one-command answer to "let me watch a run": the GM is NOT in
    // the bot party (by design — see DcTestRunManager), so watching used to
    // mean hand-running `.appear <botname>` then `.dc spectate`, and the addon
    // button refuses outright because its transport is the party channel.
    //
    // Sequence: hide the GM (mobs must not aggro the watcher and corrupt the
    // run), bind + teleport to the run instance's ENTRANCE (the body stays out
    // of the party's way — farsight does the actual watching), and arm the
    // follow camera to start on arrival — the teleport is asynchronous, and the
    // teleport teardown hook deliberately stops any live camera on the way out,
    // so the camera cannot be started here. `.dc test watch off` ends it and
    // puts the GM's own visibility back.
    //
    // Watching a SECOND run is the same command again, with no manual cleanup
    // in between: DcWatchHop works out which binds have to be released and
    // whether the teleport must be forced far, because the bind made for the
    // previous run would otherwise decide where this teleport lands. See
    // Util/DcWatchHop.h for why each of those is load-bearing.
    //
    // `.dc test watch next` hops to the run after the one being watched and
    // wraps, so a plan's worth of concurrent runs can be toured on one command
    // without reading runIds off `.dc test status`. It refuses (and stays put)
    // when there is nowhere to go — see DcTestRunManager::NextWatchTarget.
    static bool HandleTestWatch(ChatHandler* handler, Tail selectorArg)
    {
        if (DcDisabledNotice(handler))
            return true;

        Player* gm = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        if (!gm)
        {
            handler->SendSysMessage("This command must be used in-game.");
            return true;
        }

        std::string selector(selectorArg);
        if (selector == "off" || selector == "stop")
        {
            // Unconditional: Stop also disarms a request that is still waiting
            // out a loading screen, which IsActive can't see. It announces on
            // its own when a camera was actually running.
            bool const wasActive = DcSpectator::IsActive(gm);
            DcSpectator::Stop(gm);
            if (!wasActive)
                handler->SendSysMessage("No spectator camera running (any pending watch request is cancelled).");

            // Leave the instance system the way we found it. A watcher parked
            // inside a finished test copy holds it open and stays saved to it —
            // on a heroic map, that is the map's daily lockout spent on a run
            // that is already over. Body back out first (the recall position
            // was taken on the way in), then drop the binds we made.
            std::vector<DcWatchHop::Bind> const held = HeldWatchBinds(gm);
            if (!held.empty())
            {
                bool const insideAWatchedCopy =
                    gm->IsInWorld() &&
                    std::any_of(held.begin(), held.end(),
                                [gm](DcWatchHop::Bind const& b)
                                {
                                    return b.mapId == gm->GetMapId() &&
                                           b.instanceId == gm->GetInstanceId();
                                });
                if (insideAWatchedCopy && !gm->IsBeingTeleported())
                {
                    gm->TeleportTo(gm->m_recallMap, gm->m_recallX, gm->m_recallY,
                                   gm->m_recallZ, gm->m_recallO);
                    handler->SendSysMessage("Returned to where you were before watching.");
                }
                ReleaseWatchBinds(gm, held);
            }
            return true;
        }

        ObjectGuid tankGuid;
        std::string msg;
        std::string dungeonToken;
        // "next" tours the live runs instead of naming one: the run after the
        // instance the watcher is standing in, wrapping. It resolves to a
        // target like any other selector, so the hop below is unchanged.
        bool const resolved =
            selector == "next"
                ? DcTestRunManager::Instance().NextWatchTarget(gm, &tankGuid, &msg, &dungeonToken)
                : DcTestRunManager::Instance().WatchTarget(selector, &tankGuid, &msg, &dungeonToken);
        if (!resolved)
        {
            handler->SendSysMessage(msg);
            return true;
        }

        Player* tank = ObjectAccessor::FindConnectedPlayer(tankGuid);
        if (!tank || !tank->IsInWorld())
        {
            handler->SendSysMessage("That run's tank isn't in the world yet — try again in a moment.");
            return true;
        }

        handler->PSendSysMessage("Watching {}", msg);

        Map* tankMap = tank->GetMap();
        Difficulty const tankDiff = tank->GetDifficulty(tankMap->IsRaid());
        InstanceSave* targetSave = sInstanceSaveMgr->GetInstanceSave(tank->GetInstanceId());

        // Key binds the way InstanceSaveMgr stores them: by the SAVE's
        // difficulty, which is already normalised for shared-difficulty maps.
        // PlayerUnbindInstance does NOT re-normalise its argument, so a release
        // keyed off the tank's raw difficulty could miss the row it must drop.
        DcWatchHop::Bind const target{
            tank->GetMapId(),
            static_cast<uint8>(targetSave ? targetSave->GetDifficulty() : tankDiff),
            tank->GetInstanceId()};

        // What the core thinks this watcher is saved to on the run's map right
        // now. It may name a copy we never bound them to (their own lockout),
        // and either way it is what PlayerGetDestinationInstanceId will hand
        // the teleport unless we clear it.
        uint32 boundInstanceId = 0;
        if (InstancePlayerBind* bind = sInstanceSaveMgr->PlayerGetBoundInstance(
                gm->GetGUID(), target.mapId, Difficulty(target.difficulty)))
            if (bind->save)
                boundInstanceId = bind->save->GetInstanceId();

        std::vector<DcWatchHop::Bind> const held = HeldWatchBinds(gm);
        DcWatchHop::Plan const plan = DcWatchHop::Decide(
            {gm->GetMapId(), gm->GetInstanceId()}, target, boundInstanceId, held);

        // Already standing in the run's copy: nothing to teleport, just take
        // the seat.
        if (plan.alreadyThere && gm->IsInWorld())
        {
            std::string whyNot;
            if (!DcSpectator::StartFollow(gm, tank, &whyNot))
                handler->SendSysMessage(whyNot);
            return true;
        }

        // Hopping straight from one run to the next: end the old camera HERE,
        // not inside TeleportTo's teardown hook. Stop undoes a GM-mode flip we
        // made, so letting it fire mid-flight would un-hide the watcher in the
        // middle of the next run AND lose the flag that records the flip. Ask
        // first, stop second, re-apply third.
        bool gmModeApplied = DcSpectator::HiddenByWatch(gm);
        DcSpectator::Stop(gm);

        // Hide the watcher before they land. A visible, targetable GM in the
        // instance pulls aggro and invalidates the very run being observed.
        // DcSpectator::Stop restores this exactly when we were the ones to
        // change it — and only then, so a GM who was already in GM mode of
        // their own accord stays that way.
        if (!gm->IsGameMaster())
        {
            gm->SetGameMaster(true);
            if (!gmModeApplied)
                handler->SendSysMessage("GM mode enabled so the run doesn't see you (restored when you stop).");
            gmModeApplied = true;
        }

        // Release before binding, never bind over the top. PlayerBindToInstance
        // overwrites the row in place without calling RemovePlayer on the save
        // it drops (leaking the watcher onto a finished copy's player list),
        // and its `!bind.perm || permanent` ASSERT would take the server down
        // outright if a heroic lockout ever sat where a normal bind is going.
        ReleaseWatchBinds(gm, plan.release);
        if (plan.bindToTarget && targetSave)
        {
            sInstanceSaveMgr->PlayerBindToInstance(gm->GetGUID(), targetSave,
                                                   !targetSave->CanReset(), gm);
            g_watchBinds[gm->GetGUID()].push_back(target);
        }

        if (tankMap->IsRaid())
            gm->SetRaidDifficulty(tank->GetRaidDifficulty());
        else
            gm->SetDungeonDifficulty(tank->GetDungeonDifficulty());

        // `.recall` (and `watch off`) get the GM back out — but only snapshot
        // the way IN from the outside world. Hopping run-to-run must not
        // overwrite it with a spot inside the instance being left, or there is
        // no longer anywhere to go back to.
        bool const hoppingBetweenRuns =
            gm->IsInWorld() &&
            std::any_of(held.begin(), held.end(),
                        [gm](DcWatchHop::Bind const& b)
                        {
                            return b.mapId == gm->GetMapId() &&
                                   b.instanceId == gm->GetInstanceId();
                        });
        if (!hoppingBetweenRuns)
            gm->SaveRecallPosition();

        // Land at the instance ENTRANCE, not on the tank. Farsight renders from
        // the seer's position, so the camera looks the same either way — but
        // dropping the GM's body into the middle of a live pull puts it in
        // collision range of the party (and of anything the pull picks up), and
        // leaves it standing there once the camera stops. The entrance is the
        // quiet, already-cleared end of the instance.
        //
        // Preference order: the run's own registry row (per-WING for split maps
        // like Dire Maul, where a bare map lookup can't tell the wings apart),
        // then the map's entrance areatrigger, then the tank as a last resort.
        float tx = tank->GetPositionX();
        float ty = tank->GetPositionY();
        float tz = tank->GetPositionZ();
        float to = tank->GetOrientation();
        if (DcTestDungeonRegistry::Row const* row = DcTestDungeonRegistry::Find(dungeonToken);
            row && row->mapId == tank->GetMapId())
        {
            tx = row->x;
            ty = row->y;
            tz = row->z;
            to = row->o;
        }
        else if (AreaTriggerTeleport const* at = sObjectMgr->GetMapEntranceTrigger(tank->GetMapId()))
        {
            tx = at->target_X;
            ty = at->target_Y;
            tz = at->target_Z;
            to = at->target_Orientation;
        }

        // Arm the camera AFTER the teleport call, never before: TeleportTo
        // fires PLAYERHOOK_ON_BEFORE_TELEPORT synchronously, and that hook
        // calls DcSpectator::Stop — which disarms pending requests. Arming
        // first would have the teleport immediately cancel its own camera.
        //
        // forceNewInstance is what makes run-to-run hopping work on the SAME
        // map: TeleportTo's near-teleport branch triggers on the map id alone,
        // so without it the GM would just slide around inside the copy they
        // are trying to leave.
        if (!gm->TeleportTo(tank->GetMapId(), tx, ty, tz, to, 0, nullptr,
                            plan.forceNewInstance))
        {
            if (gmModeApplied)
                gm->SetGameMaster(false);
            // Don't leave a lockout behind for a copy the GM never reached.
            if (plan.bindToTarget && targetSave)
                ReleaseWatchBinds(gm, {target});
            handler->SendSysMessage("Teleport into the run's instance was refused.");
            return true;
        }

        DcSpectator::RequestFollowOnArrival(gm, tankGuid, gmModeApplied);
        return true;
    }

    // --- `.dc test plan` — batched campaigns (N runs, capped concurrency) ----

    // Unlike `.dc test start`, a plan does NOT need its issuer up front: the
    // scheduler re-resolves one per launch and waits out an in-flight driver
    // login. That matters because the very first console/dashboard start is
    // the click that kicks that login off — requiring an issuer here rejected
    // exactly the request that caused the driver to come online.
    static bool HandleTestPlanStart(ChatHandler* handler, Tail args)
    {
        if (DcDisabledNotice(handler))
            return true;

        Player* issuer = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        if (!issuer)
        {
            std::string why;
            DcTestDriver::Readiness const ready = DcTestDriver::Ensure(&why);
            if (ready == DcTestDriver::Readiness::Unavailable)
            {
                handler->SendSysMessage("Test plan not started: " + why);
                return true;
            }
            issuer = DcTestDriver::Get();  // nullptr while the login is in flight
        }

        DcTestPlan::ParseResult const parsed = DcTestPlan::ParseStartArgs(std::string(args));
        if (!parsed.ok)
        {
            handler->SendSysMessage(parsed.err);
            return true;
        }

        std::string msg;
        DcTestPlanManager::Instance().Start(parsed.spec, issuer, &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    static bool HandleTestPlanStatus(ChatHandler* handler)
    {
        if (DcDisabledNotice(handler))
            return true;

        handler->SendSysMessage(DcTestPlanManager::Instance().StatusText());
        return true;
    }

    // `.dc test plan stop [planId|all]` — bare = the single active plan.
    static bool HandleTestPlanStop(ChatHandler* handler, Tail selector)
    {
        if (DcDisabledNotice(handler))
            return true;

        std::string msg;
        DcTestPlanManager::Instance().Stop(std::string(selector), &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    // `.dc test plan edit <planId> [pool=…] [concurrent=N]` — retune a live
    // plan without restarting it (live runs are never aborted).
    static bool HandleTestPlanEdit(ChatHandler* handler, Tail args)
    {
        if (DcDisabledNotice(handler))
            return true;

        DcTestPlan::EditParse const parsed = DcTestPlan::ParseEditArgs(std::string(args));
        if (!parsed.ok)
        {
            handler->SendSysMessage(parsed.err);
            return true;
        }
        std::string msg;
        DcTestPlanManager::Instance().Edit(parsed.edit, &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    // `.dc test plan pause|resume [planId|all]` — stop / restart launching;
    // runs already in flight play out.
    static bool HandleTestPlanPause(ChatHandler* handler, Tail selector)
    {
        if (DcDisabledNotice(handler))
            return true;

        std::string msg;
        DcTestPlanManager::Instance().SetPaused(std::string(selector), true, &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    static bool HandleTestPlanResume(ChatHandler* handler, Tail selector)
    {
        if (DcDisabledNotice(handler))
            return true;

        std::string msg;
        DcTestPlanManager::Instance().SetPaused(std::string(selector), false, &msg);
        handler->SendSysMessage(msg);
        return true;
    }

    static bool HandleTestList(ChatHandler* handler)
    {
        if (DcDisabledNotice(handler))
            return true;

        handler->SendSysMessage("Supported test dungeons (.dc test start <token> [heroic]):");
        for (DcTestDungeonRegistry::Row const& row : DcTestDungeonRegistry::All())
            handler->SendSysMessage(Acore::StringFormat(
                "  {:<16} {} (map {}, level {}{}{})", row.token, row.name, row.mapId,
                row.recommendedLevel,
                row.heroicLevel ? Acore::StringFormat(", heroic {}", row.heroicLevel)
                                : std::string(),
                DcTestDungeonRegistry::IsScenario(row)
                    ? Acore::StringFormat(", scenario of {}", row.scenarioOf)
                    : std::string()));
        return true;
    }

    // `.dc test gear <dungeon> [heroic]` — the item-level ceilings worth running
    // that dungeon at, i.e. the same list the dashboard's start form offers.
    // Named raid tiers at the level cap, three steps around the dungeon's own
    // gear below it (see DcTestGearTiers).
    static bool HandleTestGear(ChatHandler* handler, Tail args)
    {
        if (DcDisabledNotice(handler))
            return true;

        std::string token;
        bool heroic = false;
        std::istringstream in{std::string(args)};
        std::string word;
        while (in >> word)
        {
            if (word == "heroic")
                heroic = true;
            else if (token.empty())
                token = word;
        }

        DcTestDungeonRegistry::Row const* row = DcTestDungeonRegistry::Find(token);
        if (!row)
        {
            handler->SendSysMessage("Usage: .dc test gear <dungeon> [heroic] — see .dc test list");
            return true;
        }
        if (heroic && row->heroicLevel == 0)
        {
            handler->SendSysMessage(Acore::StringFormat("'{}' has no heroic mode.", row->token));
            return true;
        }

        uint32 const level = heroic ? row->heroicLevel : row->recommendedLevel;
        handler->SendSysMessage(Acore::StringFormat(
            "{}{} at level {} — ilvl= choices (server default is {}):", row->name,
            heroic ? " heroic" : "", level,
            DC_PB_CONFIG(AutoGearScoreLimit, autoGearScoreLimit) > 0
                ? std::to_string(DC_PB_CONFIG(AutoGearScoreLimit, autoGearScoreLimit))
                : std::string("unlimited")));
        for (DcTestGearTiers::Choice const& choice : DcTestGearTiers::Ladder(row->mapId, level))
            handler->SendSysMessage(Acore::StringFormat("  ilvl={:<4} {}", choice.ilvl, choice.label));
        handler->SendSysMessage("  ilvl=none  no limit");
        return true;
    }
};

void AddSC_dungeon_clear_command()
{
    new dungeon_clear_command_script();
}
