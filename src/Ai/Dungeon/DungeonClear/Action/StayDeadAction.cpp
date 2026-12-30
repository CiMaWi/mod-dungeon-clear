/*
 * mod-dungeon-clear — StayDeadAction.cpp
 */

#include "StayDeadAction.h"

#include "Group.h"
#include "InstanceScript.h"
#include "Map.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "Timer.h"
#include "Ai/Awareness/Awareness.h"
#include "Ai/Awareness/DeadRules.h"
#include "Ai/Dungeon/DungeonClear/Action/DcWipeActions.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonEventTables.h"
#include "Ai/Dungeon/DungeonClear/DcRunState.h"
#include "Ai/Dungeon/DungeonClear/Settings/DcSettings.h"
#include "Ai/Dungeon/DungeonClear/Util/DcCombatFlag.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPartyState.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTargeting.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWipeRules.h"

namespace
{
    // kBodyHoldMs (awareness AW29, a tuning value): the longest a body waits for a resurrection, counted from
    // the first call that saw it dead. Longer than the module's recovery timeout in a 5-man (PostCombatRezTimeoutSecs,
    // 90 s out of combat), so that recovery ends first. A raid's budget (180 s, plus 30 s per further body up to
    // 360 s, combat not counted) can outlast the hold: a body not raised by then releases.
    using DcWipeRules::kBodyHoldMs;
    // The "often" trigger asks every few seconds while the bot is dead; a longer silence means it lived in between
    // (or was logged out), so the next call starts a new death's clock
    constexpr uint32 NEW_DEATH_GAP_MS = 60 * IN_MILLISECONDS;

    // The classes that can raise a body: mod-dungeon-clear's rez classes (DcRezRecovery's IsRezClass); playerbots'
    // party resurrection raises with the same spells in any group
    bool CanRaise(Player const* p)
    {
        switch (p->getClass())
        {
            case CLASS_PRIEST:
            case CLASS_PALADIN:
            case CLASS_SHAMAN:
            case CLASS_DRUID:
                return true;
            default:
                return false;
        }
    }

    // A living member of the bot's group in the bot's own instance (the same map object, not only the same map id)
    // that can raise it; one told to "wait here" raises nobody (groups-4 GD.14). A walk of the group, no allocation
    bool RaiserBeside(Player* bot)
    {
        Group* group = bot->GetGroup();
        if (!group)
            return false;
        Map const* map = bot->GetMap();
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (member && member != bot && member->IsInWorld() && member->GetMap() == map && member->IsAlive() &&
                CanRaise(member) && !DcPartyState::WaitsByOrder(bot, member))
                return true;
        }
        return false;
    }

    // A raid regroup can still come for the bot's run: mod-dungeon-clear's run of the group is live (enabled, not
    // paused, its recovery on) on a map whose wipe regroups at the entrance (DcRezRecovery: a raid map or the
    // Oculus). Read only: DcRezRecovery::Evaluate stamps the recovery's clock and is the trigger's to call. When the
    // run gives up it disables itself, which ends this hold
    bool RegroupCanCome(Player* bot)
    {
        Map const* map = bot->GetMap();
        if (!map->IsRaid() && bot->GetMapId() != DcOculus::MAP_ID)
            return false;
        if (!DcRezRecovery::Enabled(bot))
            return false;
        Player* owner = DcLeaderSignal::FindRunOwner(bot);
        PlayerbotAI* ownerAI = owner ? GET_PLAYERBOT_AI(owner) : nullptr;
        if (!ownerAI)
            return false;
        DcRunState const& run = DcRun::Of(ownerAI);
        return run.enabled && !run.paused;
    }

    // An encounter runs in the bot's instance: a ghost would not be let in (Map::CANNOT_ENTER_ZONE_IN_COMBAT)
    bool EncounterRuns(Player* bot)
    {
        InstanceScript* const script = DcTargeting::GetInstanceScript(bot);
        return script && script->IsEncounterInProgress();
    }
}  // namespace

bool DungeonClearStayDeadAction::isUseful()
{
    // Dungeon and raid maps only: a bot dead in the open world keeps stock auto-release. The hold can't be gated on
    // an active run alone: a party death auto-disables a 5-man run (DungeonClearPartyDiedTrigger), so by the time
    // bots are bodies `enabled` is often false already. Read live (not cached) so `.reload config` and per-run
    // overrides take effect without a restart; the "often" cadence makes the lookup negligible.
    // The hold applies to a body (not alive, not a ghost) on a dungeon map with PreventBotRelease on
    Map const* map = bot ? bot->GetMap() : nullptr;
    bool const holds = map && map->IsDungeon() && DcSettings::GetBool(bot, "PreventBotRelease") && bot->isDead() &&
                       !bot->HasPlayerFlag(PLAYER_FLAGS_GHOST);

    // Held only while its group can still end the hold, and never past the bound; else the stock release, which
    // keeps a real player's bot waiting for its player
    bool held = false;
    if (holds)
    {
        // The body's clock: the first call that sees it dead stands for the death
        uint32 const now = getMSTime();
        if (!bodySeen || getMSTimeDiff(lastCallMs, now) > NEW_DEATH_GAP_MS)
        {
            bodySeen = true;
            bodySinceMs = now;
        }
        lastCallMs = now;
        // A raid that runs back (PvE development WPE41) is not brought back by a regroup. Its body lies as long as the
        // others fight, so its clock counts from the fight's end, as the recovery's does
        bool const raidRunsBack = map->IsRaid() && DcWipe::RunsBack(bot);
        bool const raidFights = raidRunsBack && DcCombatFlag::AnyPartyEngagement(bot);
        if (raidFights)
            bodySinceMs = now;
        held = raidFights || (getMSTimeDiff(bodySinceMs, now) < kBodyHoldMs &&
                              (RaiserBeside(bot) || (raidRunsBack ? EncounterRuns(bot) : RegroupCanCome(bot))));
    }

    // A 5-man party's death (dungeons WD3b, WD19), or that of a raid with a purpose, is marked first, before this body
    // may release, with the hold on or off: a wipe sends every member back as a ghost, a death short of a wipe whose
    // hold has ended sends this body back on its own way; neither takes the spirit healer. The hold's answer goes in,
    // so a held body is not marked.
    if (bot)
        DcWipe::NoteBody(bot, held);

    // After a wipe the bodies lie for one that raises itself and then them. It gives that up by its own rule, which
    // waits for its place to clear (awareness AW33b), and has its way back before it releases
    if (bot && DcWipe::RiserHolds(bot))
    {
        if (!bot->GetUInt32Value(PLAYER_SELF_RES_SPELL) ||
            Awareness::SelfRise(botAI) != AwarenessRules::SelfRiseAct::Release || !AutoReleaseSpiritAction::isUseful())
            return false;
        DcWipe::RiserReleases(bot);
        return true;
    }
    if (!holds)
        return AutoReleaseSpiritAction::isUseful();

    // A body on a way back (NoteBody marked it) runs back: a raiser that rises inside after a wipe waits for the party
    // there and raises nobody, so a hold for it would last to the bound (dungeons WDL2)
    if (botAI && DcRun::Own(botAI).wipe.active)
        return AutoReleaseSpiritAction::isUseful();

    return held ? false : AutoReleaseSpiritAction::isUseful();
}
