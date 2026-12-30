/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DungeonClearActions.h"
#include "Ai/Dungeon/DungeonClear/Action/DcWipeActions.h"
#include "Ai/Dungeon/DungeonClear/Data/HealLeashRegistry.h"
#include "Ai/Awareness/Awareness.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRecord.h"
#include "Ai/Dungeon/DungeonClear/Util/DcHazard.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPartyState.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunStop.h"
#include "Ai/Dungeon/DungeonClear/Value/DungeonBossesValue.h"
#include "Ai/Steering/BreathRules.h"
#include "Mgr/Move/BotMotion.h"
#include "TestRun/DcTestRunManager.h"
#include "CharacterCache.h"
#include "PlayerbotAIConfig.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Creature.h"
#include "DBCStores.h"
#include "EventLog.h"
#include "DisableMgr.h"
#include "GameObject.h"
#include "Group.h"
#include "GroupPurposeMgr.h"
#include "InstanceScript.h"
#include "Log.h"
#include "Map.h"
#include "ModelIgnoreFlags.h"
#include "MotionMaster.h"
#include "MoveSplineInitArgs.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "PathGenerator.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Player.h"
#include "PlayerbotAIConfig.h"
#include "Position.h"
#include "ServerFacade.h"
#include "SharedDefines.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "Ai/Dungeon/DungeonClear/DcApproachState.h"
#include "Ai/Dungeon/DungeonClear/Data/DcEventDoorRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonWingRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPlayerbotCompat.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "DcStrategyGate.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearApproach.h"
#include "Ai/Dungeon/DungeonClear/Util/DcEngageGeometry.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearMath.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearApproachIo.h"
#include "Ai/Dungeon/DungeonClear/Settings/DcSettings.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonClearRouteRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonEventRegistry.h"
#include "Ai/Dungeon/DungeonClear/Overrides/ObjectiveHookRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.h"
#include "Ai/Dungeon/DungeonClear/Util/ChunkedPathfinder.h"
#include "Ai/Dungeon/DungeonClear/Util/DcCombatPurge.h"
#include "Ai/Dungeon/DungeonClear/Util/DcDoorPolicy.h"
#include "Ai/Dungeon/DungeonClear/Util/DcMovement.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPartyRunRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRunWing.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSectionPoints.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSocialQuarantine.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTargeting.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTickMemo.h"
#include "Ai/Dungeon/DungeonClear/Util/DcWayPull.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearTuning.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearUtil.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonPathFollower.h"
#include "Ai/Dungeon/DungeonClear/Util/NavmeshSnap.h"
#include "Ai/Dungeon/DungeonClear/Value/DungeonClearStateValues.h"
#include "Playerbots.h"
#include "PullStrategy.h"
#include "DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Util/DcPlayerbotsConfig.h"

namespace DcActionShared
{

    // The EQUIPPED RANGED WEAPON as an opener, when the class ability isn't
    // available. Mirrors playerbots' own CastShootAction: read the ranged slot and
    // use the auto-shot for what is in it — 3018 "Shoot" for a bow/gun/crossbow,
    // 2764 "Throw" for a thrown weapon.
    //
    // This is not a nicety. A warrior's class opener is HEROIC THROW, which is
    // learned at level 71 — so at the level dungeons are run, EVERY warrior tank
    // has no class opener and body-tags. That is tolerable in a corridor
    // and not tolerable at all for a plan whose entire premise is tagging from a
    // measured spot without moving off it. A thrown/ranged auto-shot covers exactly
    // that gap, at real range, for any class whose ability is missing or untrained.
    std::optional<ResolvedPullSpell> ResolveRangedWeaponPull(PlayerbotAI* botAI, Player* bot)
    {
        if (!botAI || !bot)
            return std::nullopt;
        Item const* const ranged =
            bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED);
        if (!ranged || !ranged->GetTemplate())
            return std::nullopt;

        uint32 shootId = 0;
        uint32 ammoSubClass = 0;
        bool needsAmmo = false;
        switch (ranged->GetTemplate()->SubClass)
        {
            case ITEM_SUBCLASS_WEAPON_GUN:
                shootId = 3018;
                needsAmmo = true;
                ammoSubClass = ITEM_SUBCLASS_BULLET;
                break;
            case ITEM_SUBCLASS_WEAPON_BOW:
            case ITEM_SUBCLASS_WEAPON_CROSSBOW:
                shootId = 3018;
                needsAmmo = true;
                ammoSubClass = ITEM_SUBCLASS_ARROW;
                break;
            case ITEM_SUBCLASS_WEAPON_THROWN:
                shootId = 2764;
                break;
            default: return std::nullopt;   // wand/relic/idol — not a pull
        }

        // DELIBERATELY NO HasSpell GATE HERE, unlike the class opener above.
        //
        // "Shoot" (3018) and "Throw" (2764) are not learned spells in 3.3.5 — they
        // come with the equipped weapon, and nothing puts them in a spellbook. So
        // HasSpell is false for them on EVERY character: a query across this realm's
        // whole `character_spell` table returns zero rows for 3018, 2764, 75 and
        // 5019. This function carried that gate from the day it was written, which
        // made the entire ranged fallback dead code — it could never once have fired,
        // and the level-70 warrior it exists for went on body-tagging (live: prot
        // warrior Ushkuk, tr-20260803-124151-3, with The Boomstick equipped and 1000
        // rounds in the bag).
        //
        // The gate is right for the class opener and wrong here, and the difference
        // is the name lookup. There, the id comes from the "spell id" VALUE resolved
        // from a name, which falls through to the bot's PET spellbook when the bot
        // doesn't know it — so without HasSpell the server is asked to force a pull
        // the tank never learned. Here the id is a literal, there is no name and no
        // pet to confuse it with, and the real precondition is the WEAPON. Which is
        // exactly how playerbots' own CastShootAction does it: shootSpellId straight
        // to CanCastSpell/CastSpell, no HasSpell anywhere.
        //
        // What DOES have to be checked is ammunition. A gun, bow or crossbow with an
        // empty ammo slot cannot fire, and the failure would land on the caller as a
        // silently-failed cast — which for a scripted pull means a body-tag walk into
        // the room the plan exists to stay out of. A thrown weapon needs none.
        //
        // AND IT HAS TO BE THE RIGHT AMMUNITION. "Is the slot non-empty" was the
        // obvious reading and it is not the condition the server checks: a gun takes
        // BULLETS and a bow or crossbow takes ARROWS, and loading one into the other
        // is not a partial success but an outright SPELL_FAILED_NO_AMMO. Because the
        // slot is occupied, every "do I have ammo" test upstream passes and the only
        // symptom is a cast that quietly returns false.
        //
        // Live (tr-20260803-154419-13 and -17): both prot warriors carried Rifle of
        // the Stoic Guardian — a gun — with Timeless Arrows loaded, so the whole
        // ranged fallback resolved happily and then failed at the cast every tick. A
        // warrior has no class opener at 70 either (Heroic Throw is 71), so the tank
        // had nothing at all: it stood on Selin's east stand spot for the full 47s leg
        // budget without pulling and then walked into the room. Every druid and
        // paladin tank in the same plan pulled normally, which is exactly why it read
        // as random rather than as a gear bug.
        //
        // Rejecting the mismatch here is what turns that into an honest fall-through:
        // no pull spell resolves, so the caller stops waiting on a tag that can never
        // land. (The provisioning side of the same bug — InitAmmo re-run only for
        // hunters after the spec re-gear swapped the weapon — is fixed in
        // DcTestRunJob; this is the guard for a real player's mismatched slot.)
        if (needsAmmo)
        {
            uint32 const ammoId = bot->GetUInt32Value(PLAYER_AMMO_ID);
            if (!ammoId)
                return std::nullopt;
            ItemTemplate const* const ammo = sObjectMgr->GetItemTemplate(ammoId);
            if (!ammo || ammo->Class != ITEM_CLASS_PROJECTILE ||
                ammo->SubClass != ammoSubClass)
                return std::nullopt;
        }

        // THE SPELL'S OWN RANGE, from the spell store — the second reason this
        // fallback never worked.
        //
        // It used to ask botAI->GetRange("shoot"), described here as the "real weapon
        // range". It is nothing of the sort: PlayerbotAI::GetRange maps "shoot"
        // straight to DC_PB_CONFIG(ShootDistance, shootDistance), a config knob for how close a
        // bot likes to stand when shooting, which defaults to 5.0 and is not set in
        // this deployment. So the pick came back as min 8 / max 5 — an empty interval.
        // Even with the HasSpell gate gone, the caller's `d >= minRange && d <=
        // maxRange` could never be satisfied at any distance.
        //
        // The number that governs is the one the server will check, and Spell::Check
        // Range uses GetSpellMaxRangeForTarget — the spell's range, full stop.
        // ItemTemplate::RangedModRange is loaded but only ever sent to the client, so
        // the weapon does not scale it. Both auto-shots are 0-30yd, which is why the
        // 8yd floor of the class openers carries over unchanged.
        SpellInfo const* const info = sSpellMgr->GetSpellInfo(shootId);
        if (!info)
            return std::nullopt;
        float const maxRange = info->GetMaxRange(/*positive*/ false);
        if (maxRange <= 0.0f)
            return std::nullopt;
        return ResolvedPullSpell{shootId, 8.0f, maxRange};
    }

    // Resolve the opener to a usable spell id, but ONLY one the tank itself
    // trained — a rule that applies to the CLASS OPENER and not to the ranged-weapon
    // fallback below it; see ResolveRangedWeaponPull for why the distinction matters
    // and what it cost to conflate them.
    // botAI->CastSpell(name) is NOT a sufficient gate on its own: the
    // "spell id" value falls back to the bot's PET spellbook when the bot doesn't
    // know the spell, and CastSpell then builds the spell on the bot regardless of
    // knowledge — i.e. the server quietly FORCES the tank to "cast" a pull it never
    // learned. Requiring bot->HasSpell(id) (player-only; never the pet) means an
    // untrained tank falls through to the ranged weapon, and only then walks in.
    //
    // Which spell is the opener is the base module's answer (its class pull
    // strategies), so the two never name different ones. No class opener nearer
    // than the minimum range is one: that would be a touch.
    std::optional<ResolvedPullSpell> ResolvePullSpell(PlayerbotAI* botAI, Player* bot, Unit* target)
    {
        if (!botAI || !bot || !target)
            return std::nullopt;
        constexpr float minRange = 8.0f;
        PullStrategy* const pull =
            dynamic_cast<PullStrategy*>(botAI->GetAiObjectContext()->GetStrategy("pull"));
        std::string const name = pull ? pull->GetPullActionNameFor(target) : "";
        if (!name.empty() && name != "shoot")
        {
            uint32 const spellId =
                botAI->GetAiObjectContext()->GetValue<uint32>(DcKey::Stock::SpellId, name)->Get();
            SpellInfo const* const info = spellId ? sSpellMgr->GetSpellInfo(spellId) : nullptr;
            if (info && bot->HasSpell(spellId) && info->GetMaxRange(/*positive*/ false) > minRange)
                return ResolvedPullSpell{spellId, minRange, info->GetMaxRange(false)};
        }
        // No class opener, or the tank never trained it.
        // Fall back to whatever is in the ranged slot before giving up and walking in.
        return ResolveRangedWeaponPull(botAI, bot);
    }

    bool IsBotMember(ObjectGuid guid)
    {
        Player* const member = ObjectAccessor::FindConnectedPlayer(guid);
        uint32 const account = member ? 0 : sCharacterCache->GetCharacterAccountIdByGuid(guid);
        return DcWipeRules::CountsAsBot(member, member && GET_PLAYERBOT_AI(member),
                                        member && DcPlayerbotCompat::IsSelfBot(member),
                                        account && sPlayerbotAIConfig.IsInRandomAccountList(account));
    }

    bool IsAllBotParty(Player* bot)
    {
        Group* const group = bot ? bot->GetGroup() : nullptr;
        if (!group)
            return false;
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
            if (!IsBotMember(slot.guid))
                return false;
        return true;
    }

    bool IsPersonsDungeon(Player* bot)
    {
        Group* const group = bot ? bot->GetGroup() : nullptr;
        if (!group)
            return false;
        std::shared_ptr<GroupPurposeMgr::View const> const view = GroupPurposeMgr::Instance().CurrentView();
        auto const found = view->byGroup.find(group->GetGUID().GetCounter());
        return found != view->byGroup.end() && found->second.withPerson &&
               found->second.kind == GroupPurposeRules::Kind::Dungeon;
    }

    bool AcceptsParty(Player* bot, std::string const& source)
    {
        bool const byPurpose = source == kPurposeStartSource || source == kResumeStartSource;
        return DcPartyRunRules::Accepts(byPurpose, IsAllBotParty(bot), byPurpose && IsPersonsDungeon(bot));
    }

    namespace
    {
        using GroupPurposeRules::StartWord;

        // Why AcceptsParty took no party: a person that is offline, else one that is here
        StartWord NotAcceptedWord(Group* group)
        {
            for (Group::MemberSlot const& slot : group->GetMemberSlots())
                if (!ObjectAccessor::FindConnectedPlayer(slot.guid) && !IsBotMember(slot.guid))
                    return StartWord::MemberOffline;
            return StartWord::Player;
        }

        StartWord NoLeaderWord(Player* reference)
        {
            bool anyTank = false;
            bool tankHere = false;
            bool tankElsewhere = false;
            bool unread = false;
            for (Group::MemberSlot const& slot : reference->GetGroup()->GetMemberSlots())
            {
                Player* const member = ObjectAccessor::FindConnectedPlayer(slot.guid);
                if (!member)
                {
                    unread = true;
                    continue;
                }
                if (!PlayerbotAI::IsTank(member))
                    continue;
                anyTank = true;
                if (!member->IsAlive())
                    continue;
                if (member->GetMap() == reference->GetMap())
                    tankHere = true;
                else
                    tankElsewhere = true;
            }
            return GroupPurposeRules::NoLeaderWord(anyTank, tankHere, tankElsewhere, unread);
        }
    }

    PartyStart StartPartyRun(Player* bot, std::string const& wing, char const* source)
    {
        if (!bot || !bot->GetGroup())
            return {false, "refused: not in a party", StartWord::Other};
        if (!AcceptsParty(bot, source))
            return {false, "refused: the party holds a player",
                    NotAcceptedWord(bot->GetGroup())};
        Player* const leader = DcLeaderSignal::FindLeaderTank(bot);
        PlayerbotAI* const leaderAI = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
        if (!leaderAI)
            return {false, "refused: no living tank bot of the party on its map", NoLeaderWord(bot)};
        if (!leader->GetMap() || !leader->GetMap()->IsDungeon())
            return {false, "refused: the leader " + leader->GetName() + " is not in a dungeon",
                    StartWord::LeaderOutside};

        // Members in the leader's instance: a member that entered on its own
        // gets an instance copy of its own and never joins the run.
        uint32 members = 0;
        uint32 together = 0;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* const member = ref->GetSource())
            {
                ++members;
                if (member->GetMap() == leader->GetMap())
                    ++together;
            }
        std::string const where = " leader=" + leader->GetName() + " map=" + std::to_string(leader->GetMapId()) +
                                  " instance=" + std::to_string(leader->GetInstanceId()) +
                                  " together=" + std::to_string(together) + "/" + std::to_string(members);
        // A second `dc on` would reset the running run's state.
        if (DcRun::Of(leaderAI).enabled)
            return {true, "ok, already running," + where};

        DcStrategyGate::Reconcile(leader);
        leaderAI->DoSpecificAction("dc on", Event(source, wing, nullptr), true);
        if (!DcRun::Of(leaderAI).enabled)
            return {false, "refused: dc on did not start the run (" + DcRun::Of(leaderAI).refusal + ")," + where,
                    StartWord::Other};
        return {true, "ok," + where};
    }

    namespace
    {
        // The run's roster as `speaker` has it: any member inside, since the run's owner may be on its way back
        std::vector<DungeonBossInfo> RosterOf(Player* speaker)
        {
            PlayerbotAI* const speakerAI = GET_PLAYERBOT_AI(speaker);
            return speakerAI ? speakerAI->GetAiObjectContext()
                                   ->GetValue<std::vector<DungeonBossInfo>>(DcKey::DungeonBosses)
                                   ->Get()
                             : DungeonBossesValue::Of(speaker);
        }

        // The bosses of a run's part of the instance that are down, as the boss row counts them
        uint32 BossIndexOf(DcRunState const& run, std::vector<DungeonBossInfo> const& bosses, Map* map,
                           uint32 completedMask)
        {
            // The run wing's encounter bits (Blackrock Spire and the like), so the other wing's kills do not count.
            uint32 wingMask = 0;
            if (DcRunWing::Holds(run.runWing, map->GetInstanceId()))
                if (DungeonWingLayout const* layout = DungeonWingRegistry::Get(map->GetId()))
                    for (DungeonWing const& wing : layout->wings)
                        if (wing.token == run.runWing.token)
                            wingMask = wing.encounterMask;
            return DcRunRowRules::BossIndex(completedMask, wingMask, static_cast<uint32>(bosses.size()));
        }
    }

    namespace
    {
    // The rows of one credit, on `speaker`: `boss`, and `section` where a section ended
    void WriteRunBossRow(Player* speaker, DcRunState& run, Map* map, uint32 completedMask,
                         std::list<DungeonEncounter const*> const* encounters, uint32 creditedBits)
    {
        std::vector<DungeonBossInfo> const bosses = RosterOf(speaker);
        uint32 const runMap = run.runMap ? run.runMap : map->GetId();
        EventLog::DungeonRun(speaker, runMap, "boss", BossIndexOf(run, bosses, map, completedMask),
                             static_cast<uint32>(bosses.size()));

        // The sections this credit ended, on the run's own roster (already wing filtered), in their order. A boss
        // the run's team passes as an objective still cuts its section (DcSectionPoints::Points), so the numbers are
        // the ones `dc sections` lists. A section still pending from an earlier credit of the same fight is written
        // here: its party went on and killed another section's boss (DcSectionRules).
        DcSectionRules::Model const model =
            DcSectionRules::Build(DcSectionPoints::Points(runMap, bosses, encounters), DcSectionRules::Pos{}, {});
        std::vector<uint32> ended;
        for (uint32 bit = 0; bit < 32; ++bit)
            if (creditedBits & (1u << bit))
                if (uint32 const number = model.SectionOfBoss(bit))
                    ended.push_back(number);
        std::sort(ended.begin(), ended.end());
        ended.erase(std::unique(ended.begin(), ended.end()), ended.end());
        for (uint32 const number : ended)
            if (uint32 const passed =
                    DcSectionRules::OnBossDown(run.section, number, static_cast<uint32>(model.sections.size())))
                EventLog::DungeonRun(speaker, runMap, "section", passed);
    }
    }

    void PassOver(DcRunState& run, Player* owner, uint32 entry)
    {
        if (!owner)
        {
            run.passedOver.push_back(entry);
            return;
        }
        GET_PLAYERBOT_AI(owner)
            ->GetAiObjectContext()
            ->GetValue<std::unordered_set<uint32>&>(DcKey::Skipped)
            ->Get()
            .insert(entry);
    }

    void TakePassedOver(PlayerbotAI* ownerAI)
    {
        DcRunState& run = DcRun::Of(ownerAI);
        run.awayTarget = 0;
        if (run.passedOver.empty())
            return;
        AiObjectContext* const context = ownerAI->GetAiObjectContext();
        context->GetValue<std::unordered_set<uint32>&>(DcKey::Skipped)
            ->Get()
            .insert(run.passedOver.begin(), run.passedOver.end());
        context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Reset();
        run.passedOver.clear();
    }

    bool GiveUpOptionalBoss(PlayerbotAI* ownerAI, Map* map, DcOptionalBossRules::Lost lost)
    {
        return ownerAI && GiveUpOptionalBoss(ownerAI->GetBot(), map, lost);
    }

    bool GiveUpOptionalBoss(Player* speaker, Map* map, DcOptionalBossRules::Lost lost)
    {
        char const* const word = DcOptionalBossRules::RowWord(lost);
        DcRunState* const found = word && map ? DcRecord::RunHere(speaker) : nullptr;
        uint32 const entry = found ? found->optionalBoss.entry : 0;
        if (!entry)
            return false;

        DcRunState& run = *found;
        uint32 const runMap = run.runMap ? run.runMap : map->GetId();
        PassOver(run, DcLeaderSignal::FindRunOwner(speaker), entry);
        DcOptionalBossRules::Aim(run.optionalBoss, 0);
        if (run.selectedBossEntry == entry)
            run.selectedBossEntry = 0u;
        EventLog::DungeonRun(speaker, runMap, word, entry, 1);
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] optional boss {} given up ({}) -> the run goes on",
                 speaker->GetName(), entry, word);

        // Its section is passed as one whose boss fell: the row comes with the party's next pull
        std::vector<DungeonBossInfo> const bosses = RosterOf(speaker);
        DcSectionRules::Model const model = DcSectionRules::Build(
            DcSectionPoints::Points(runMap, bosses, sObjectMgr->GetDungeonEncounterList(runMap, map->GetDifficulty())),
            DcSectionRules::Pos{}, {});
        for (DungeonBossInfo const& info : bosses)
            if (info.entry == entry)
                if (uint32 const passed =
                        DcSectionRules::OnBossDown(run.section, model.SectionOfBoss(info.encounterIndex),
                                                   static_cast<uint32>(model.sections.size())))
                    EventLog::DungeonRun(speaker, runMap, "section", passed);
        return true;
    }

    void PrepareBreath(Player* leader, Creature const* boss)
    {
        // Every water-breathing means lasts for minutes, and the way down begins within this of the boss
        constexpr float NEAR_YARDS = 60.0f;
        constexpr uint32 LOOK_MS = 1000;

        Group* const group = leader->GetGroup();
        DcRunState& run = DcRun::Of(GET_PLAYERBOT_AI(leader));
        uint32 const now = std::max<uint32>(getMSTime(), 1u);
        if (!group || !boss || !boss->IsAlive() || leader->IsInCombat() ||
            (run.breathLookMs && getMSTimeDiff(run.breathLookMs, now) < LOOK_MS) ||
            leader->GetExactDist(boss) > NEAR_YARDS || !boss->IsUnderWater())
            return;
        run.breathLookMs = now;

        std::vector<Player*> members;
        std::vector<float> dealers;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (!member || !member->IsInWorld() || member->GetMap() != leader->GetMap() || !member->IsAlive() ||
                (member != leader && DcPartyState::WaitsByOrder(leader, member)))
                continue;
            PlayerbotAI* const memberAI = GET_PLAYERBOT_AI(member);
            if (!PlayerbotAI::IsTank(member) && !PlayerbotAI::IsHeal(member))
                dealers.push_back(Awareness::FightSeconds(memberAI));
            if (memberAI && member->GetExactDist(boss) <= NEAR_YARDS)
                members.push_back(member);
        }
        if (dealers.empty())
            dealers.push_back(Awareness::FightSeconds(GET_PLAYERBOT_AI(leader)));
        float const seconds = DcOptionalBossRules::FightSeconds(dealers, boss->GetCreatureTemplate()->ModHealth);
        float const depth = std::max(boss->GetLiquidData().Level - boss->GetPositionZ(), 0.0f);
        for (Player* const member : members)
        {
            PlayerbotAI* const memberAI = GET_PLAYERBOT_AI(member);
            std::optional<uint32> const full = member->GetFullBreath();
            if (!full || !BotMotion::HasBreathMeans(*member))
                continue;
            Breath::Piece const dive{true, depth, 1u};
            uint32 const air = Breath::AirMs(std::span<Breath::Piece const>(&dive, 1), member->GetSpeed(MOVE_SWIM),
                                             static_cast<uint32>(seconds * IN_MILLISECONDS), true);
            if (Breath::TakesBefore(air, *full, member->GetBreathLeft().value_or(*full), member->IsUnderWater()))
                BotMotion::TakeBreath(*memberAI, *member, "breath_long");
        }
    }

    void WriteBossRow(Map* map, uint32 completedMask, std::list<DungeonEncounter const*> const* encounters,
                      uint32 creditedBits)
    {
        if (!map || !map->IsDungeon())
            return;
        // Written at once: by the run's owner, or by a member inside while the owner is on its way back
        Player* speaker = nullptr;
        DcRunState* run = nullptr;
        Map::PlayerList const& players = map->GetPlayers();
        for (Map::PlayerList::const_iterator itr = players.begin(); itr != players.end(); ++itr)
        {
            Player* const member = itr->GetSource();
            PlayerbotAI* const memberAI = member ? GET_PLAYERBOT_AI(member) : nullptr;
            if (!memberAI)
                continue;
            if (DcRun::Of(memberAI).enabled)
            {
                speaker = member;
                run = &DcRun::Of(memberAI);
                break;
            }
            if (!speaker)
                if (DcRunState* const here = DcRecord::RunHere(member))
                {
                    speaker = member;
                    run = here;
                }
        }
        if (speaker)
            WriteRunBossRow(speaker, *run, map, completedMask, encounters, creditedBits);
    }

    uint32 RunPoint(PlayerbotAI* speakerAI, Map* map) { return speakerAI ? RunPoint(speakerAI->GetBot(), map) : 0; }

    uint32 RunPoint(Player* speaker, Map* map)
    {
        DcRunState const* const run = map ? DcRecord::RunHere(speaker) : nullptr;
        if (!run)
            return 0;
        InstanceMap* const instance = map->ToInstanceMap();
        InstanceScript* const script = instance ? instance->GetInstanceScript() : nullptr;
        return BossIndexOf(*run, RosterOf(speaker), map, script ? script->GetCompletedEncounterMask() : 0u);
    }

    void EndStuckRun(Player* bot, PlayerbotAI* botAI, std::string const& row, bool required, std::string const& say,
                     char const* cause)
    {
        Map* const map = bot->GetMap();
        Player* owner = DcLeaderSignal::FindRunOwner(bot);
        PlayerbotAI* ownerAI = owner && owner->GetMap() == map ? GET_PLAYERBOT_AI(owner) : nullptr;
        if (!ownerAI)
        {
            owner = bot;
            ownerAI = botAI;
        }
        DcRunState const& run = DcRun::Of(ownerAI);
        if (run.enabled)
            EventLog::DungeonRun(owner, run.runMap ? run.runMap : map->GetId(), row.c_str(), RunPoint(ownerAI, map));
        if (!required)
            return;
        DisableDungeonClear(ownerAI, say, DcRunRowRules::End::Failed, cause);
        BeginLeaving(owner);
    }

    namespace
    {
        // The run's end as the others learn it: the members away, the rows, the party's purpose. On `bot`: the run's
        // owner wherever it is, or a member inside
        void TellRunEnd(Player* bot, DcRecordRules::Facts const& run, std::string const& reason,
                        DcRunRowRules::End end, char const* cause)
        {
            // The members away hear that the run is over (dungeons-4 WJ1a); one that moves to another tank goes on.
            if (run.enabled && end != DcRunRowRules::End::None)
                if (Group const* const group = bot->GetGroup())
                {
                    bool const ownerLeft = cause && std::string_view(cause) == DcRunRowRules::kCauseLeftMap;
                    DcRecord::RunOver(run.runInstance, group->GetGUID().GetCounter(),
                                      ownerLeft ? std::max<uint32>(getMSTime(), 1u) : 0u);
                }
            DcRunRowRules::Fight fight = run.fight;
            if (run.enabled)
            {
                if (DcRunRowRules::NeedsCause(end) && !(cause && *cause))
                    LOG_ERROR("playerbots.dungeonclear", "[DC:{}] a run end without its cause ({}): the row says {}",
                              bot->GetName(), reason, DcRunRowRules::kCauseUnnamed);
                std::string const word = DcRunRowRules::EndRowWord(end, cause);
                if (!word.empty())
                {
                    // A fight the end cut short (a second wipe, a failed end) gets its row first (dungeons WD9d)
                    DcRunRowRules::FightRow row;
                    if (DcRunRowRules::ObserveFight(fight, getMSTime(), false, 0, false, row))
                        EventLog::DungeonRun(bot, run.runMap ? run.runMap : bot->GetMapId(), row.word, row.entry,
                                             row.seconds);
                    EventLog::DungeonRun(bot, run.runMap ? run.runMap : bot->GetMapId(), word.c_str(), 0,
                                         DcRunRowRules::Minutes(run.startMs, getMSTime()));
                }
                // The party's dungeon purpose hears how its run ended (dungeons WD5c); a group without one ignores it.
                // The bot's own group, read on its thread; the call only queues, the world thread ends the purpose once
                // the members are out.
                DcRunRowRules::RunOutcome const outcome = DcRunRowRules::OutcomeOf(end);
                if (outcome != DcRunRowRules::RunOutcome::None)
                    if (Group* group = bot->GetGroup())
                    {
                        if (outcome == DcRunRowRules::RunOutcome::Stuck)
                            GroupPurposeMgr::Instance().QueueRunStuck(group->GetGUID().GetCounter());
                        else
                            GroupPurposeMgr::Instance().QueueRunEnd(group->GetGUID().GetCounter(),
                                                                    outcome == DcRunRowRules::RunOutcome::Done);
                    }
            }
        }

        // What a run left in the instance `bot` stands in, and on the members beside it
        void ClearRunTraces(Player* bot)
        {
            // Post-purge target bars are the other piece of run state kept OUTSIDE
            // the bot — keyed by instance id, which the server reuses — so a bar
            // left standing would silently follow the next run into the same
            // instance and hide a legitimate target from it. See DcCombatPurge.h.
            DcCombatPurge::ClearBars(bot);
            // Hand the room back. The social quarantine is the one piece of run
            // state that lives OUTSIDE the bot — it is stored as react state on the
            // creatures themselves — so a reset that only clears context values
            // would leave a wing of the instance permanently unable to call for
            // help behind a party that has stopped clearing it. See
            // DcSocialQuarantine.h.
            DcSocialQuarantine::ReleaseAll(bot);
            // Escort mounted-ride safety net: the escort driver speed-matches party
            // BOTS to a mounted escortee (Old Hillsbrad's Thrall, 1.6x) and restores
            // them when the leg ends — but a `dc off` / party-death disable mid-ride
            // routes through HERE, after which the driver never runs again and the
            // boost would be stranded until some aura recalc happens to rewrite the
            // rate. Mirror the daze-immunity revoke above: recompute every party bot's
            // run speed from its real auras (UpdateSpeed drops the non-aura escort
            // boost and is a no-op when the rate is already correct).
            auto unboost = [](Player* p)
            {
                if (p && p->IsInWorld() && GET_PLAYERBOT_AI(p))
                    p->UpdateSpeed(MOVE_RUN, /*forced*/ true);
            };
            unboost(bot);
            if (Group* group = bot->GetGroup())
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                    if (Player* member = ref->GetSource(); member && member != bot &&
                                                           member->GetMapId() == bot->GetMapId())
                        unboost(member);
        }

        // What a run leaves on the bot that drove it, beside the run's own state
        void ResetDriver(AiObjectContext* ctx, Player* bot)
        {
            DcStatusPublisher::UnmarkActiveTank(bot->GetGUID());
            ctx->GetValue<ObjectGuid>(DcKey::EngageTrashTarget)->Set(ObjectGuid::Empty);
            ctx->GetValue<std::string&>(DcKey::StallReason)->Get().clear();
            ctx->GetValue<std::string&>(DcKey::LastSaidReason)->Get().clear();
            ctx->GetValue<std::string&>(DcKey::Phase)->Get().clear();
            ctx->GetValue<uint32>(DcKey::CurrentHop)->Set(0u);
            ctx->GetValue<std::map<ObjectGuid, uint32>&>(DcKey::LootSkip)->Get().clear();
            ctx->GetValue<ChunkedPathfinder::Result&>(DcKey::LongPath)->Reset();
            ctx->GetValue<DungeonFollowerState&>(DcKey::FollowerState)->Get() = DungeonFollowerState{};
            // One reset clears the whole approach FSM (the stuck/recovery counters,
            // the pursuit/dead-end latches, the loot-yield anchor, the position
            // sentinel + committed-boss entry, and the long-path cache state) in
            // lockstep — see DcApproachState.
            ctx->GetValue<DcApproachState&>(DcKey::ApproachState)->Get().Reset();
            // One reset clears the whole advanced-pull FSM (phase / dwell timer / camp /
            // breadcrumb trail / abort + tag latches / Dynamic verdict) in lockstep.
            ctx->GetValue<DcPullContext&>(DcKey::PullContext)->Get().Reset();
            // Pull-session teardown, previously only on the chat `dc off` path: revert
            // the pull preference to Dynamic, disarm the behavioral bool, and REVOKE the
            // leader's pull-session daze immunity. Folding these in here is the fix for a
            // party-death / dungeon-exit disable (which routes through this function)
            // leaving the tank permanently daze-immune — the revoke was formerly
            // reachable only via ApplyPullSetting and DcOffAction.
            ctx->GetValue<uint32>(DcKey::PullSetting)->Set(2u);
            ctx->GetValue<bool>(DcKey::PullMode)->Set(false);
            DcLeaderSignal::SetLeaderDazeImmunity(bot, false);
        }
    }

    void DisableDungeonClear(PlayerbotAI* botAI, std::string const& reason, DcRunRowRules::End end, char const* cause)
    {
        AiObjectContext* const ctx = botAI->GetAiObjectContext();
        Player* const bot = botAI->GetBot();
        // The DungeonRun end row's facts, as they stood before the reset (dungeons WD1b). One reset clears the whole
        // run-level state in lockstep (DcRunState); the bot may be outside its run's instance.
        bool const ownerLeft = cause && std::string_view(cause) == DcRunRowRules::kCauseLeftMap;
        DcRecordRules::Facts const run = DcRecord::EndRun(botAI, ownerLeft);
        DcRun::Own(ctx) = {};
        TellRunEnd(bot, run, reason, end, cause);
        ClearRunTraces(bot);
        ResetDriver(ctx, bot);
        DcStatusPublisher::SendAddonMessage(botAI, "CHAT\t" + reason);
        botAI->DoSpecificAction("dc status", Event(), true);

        // Run-end observer for the `.dc test` harness — cheap GUID compare,
        // no-op unless this leader is the monitored test run's tank.
        DcTestRunManager::Instance().OnRunDisabled(bot->GetGUID(), reason);
    }

    void EndRunWithoutOwner(Player* bot, Map* map, std::string const& reason, DcRunRowRules::End end,
                            char const* cause)
    {
        ObjectGuid owner;
        DcRecordRules::Facts const run = DcRecord::EndWithoutDriver(map, owner);
        TellRunEnd(bot, run, reason, end, cause);
        ClearRunTraces(bot);
        if (PlayerbotAI* const botAI = GET_PLAYERBOT_AI(bot))
            DcStatusPublisher::SendAddonMessage(botAI, "CHAT\t" + reason);
        DcTestRunManager::Instance().OnRunDisabled(owner, reason);
    }

    void TakeRunOver(PlayerbotAI* botAI)
    {
        DcStopRules::Progress places;
        if (!DcRecord::TakeOver(botAI, places))
            return;
        Player* const bot = botAI->GetBot();
        AiObjectContext* const ctx = botAI->GetAiObjectContext();
        // A run this bot drove before may have left its settings here
        ResetDriver(ctx, bot);
        ctx->GetValue<ObjectGuid>(DcKey::FallbackTarget)->Set(ObjectGuid::Empty);
        DcStatusPublisher::MarkActiveTank(bot->GetGUID());

        // As the last owner's own return would (DcWipeActions Risen): a regroup goes on, else the run does
        DcRunState& run = DcRun::Of(ctx);
        if (DcWipeRules::HoldGoesOn(run.wipeHold))
            run.pauseReason = "regrouping after a wipe";
        else
            run.OnResume();
        DcRezRecovery::ResetRunCursors(botAI);
        DcRunStop::PutPlaces(ctx, places);
        TakePassedOver(botAI);

        std::optional<DungeonBossInfo> const next =
            ctx->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Get();
        EventLog::DungeonRun(bot, run.runMap ? run.runMap : bot->GetMapId(), DcWipeRules::TakeoverWord(),
                             next ? next->entry : 0u, run.wipeCount.wipes);
        LOG_INFO("playerbots.dungeonclear",
                 "[DC:{}] takes the run over, its owner is not coming back: {} passed, {} skipped, {} wipes, next {}",
                 bot->GetName(), places.passed.size(), places.skipped.size(), run.wipeCount.wipes,
                 next ? next->name : "none");
        DcStatusPublisher::SendAddonMessage(botAI, "CHAT\tDungeon clear moved to " + bot->GetName() + ".");
        botAI->DoSpecificAction("dc status", Event(), true);
    }

    void DropLostRun(PlayerbotAI* botAI)
    {
        if (!DcRecord::TakeLost(botAI))
            return;
        Player* const bot = botAI->GetBot();
        LOG_INFO("playerbots.dungeonclear", "[DC:{}] its run went on or ended without it: its own settings are reset",
                 bot->GetName());
        // Its way back stays: it comes back as a member
        ResetDriver(botAI->GetAiObjectContext(), bot);
    }

    // Mode stays enabled. Sets a stall reason that the fallback trigger uses
    // to fire, and that `dc status` can report. Announces the reason in party
    // chat the first time it changes — repeats are suppressed until either
    // the reason text changes or `dc skip`/`dc on`/`dc off` clears it.
    void StallDungeonClear(PlayerbotAI* botAI, std::string const& reason)
    {
        AiObjectContext* ctx = botAI->GetAiObjectContext();
        ctx->GetValue<std::string&>(DcKey::StallReason)->Get() = reason;
        ctx->GetValue<DcApproachState&>(DcKey::ApproachState)->Get().doorOwnsStallReason = false;

        std::string& lastSaid = ctx->GetValue<std::string&>(DcKey::LastSaidReason)->Get();
        if (lastSaid != reason)
        {
            lastSaid = reason;
            DcStatusPublisher::SendAddonMessage(botAI, "CHAT\t" + reason);
            botAI->DoSpecificAction("dc status", Event(), true);
        }
    }


    void StallDungeonClearForDoor(PlayerbotAI* botAI, std::string const& reason)
    {
        StallDungeonClear(botAI, reason);
        botAI->GetAiObjectContext()
            ->GetValue<DcApproachState&>(DcKey::ApproachState)
            ->Get()
            .doorOwnsStallReason = true;
    }


    void ClearStall(AiObjectContext* ctx)
    {
        ctx->GetValue<std::string&>(DcKey::StallReason)->Get().clear();
        ctx->GetValue<std::string&>(DcKey::LastSaidReason)->Get().clear();
        ctx->GetValue<DcApproachState&>(DcKey::ApproachState)->Get().doorOwnsStallReason = false;
    }


    // Record the navigation micro-activity for this advance tick so the ~2s
    // status poll can report a fine-grained state to the addon (see
    // DungeonClearPhaseValue / DcStatusAction). Cheap string assignment; called
    // from each terminal movement/recovery branch of Advance::Execute. Tokens:
    // "moving", "pursuing", "recovering".
    void SetPhase(AiObjectContext* ctx, std::string const& phase)
    {
        ctx->GetValue<std::string&>(DcKey::Phase)->Get() = phase;
    }


    // Party-readiness gate for resuming the advance (HP/MP/spread). Shared body
    // in DcPartyState (one implementation with the trigger ladder, which had
    // drifted as two copies). requireNoLoot is false here: loot is handled
    // separately in Execute so it can enforce a commit-timeout; see the
    // loot-yield block there.
    bool IsBetweenPullsReady(Player* bot, AiObjectContext* context)
    {
        // Memoised within the tick (loose variant); see DcTickMemo.
        return DcTickMemoAccess::BetweenPullsReady(bot, context, /*requireNoLoot*/ false);
    }


    // Commit a freshly-built path into the cache and reset the follower so we
    // don't index off the end of a shorter polyline.
    void InstallLongPath(Player* bot, AiObjectContext* ctx, DcApproachState& appr,
                         DungeonBossInfo const& target,
                         ChunkedPathfinder::Result&& built, uint32 now, char const* how)
    {
        ChunkedPathfinder::Result& path =
            ctx->GetValue<ChunkedPathfinder::Result&>(DcKey::LongPath)->Get();
        path = std::move(built);
        appr.longPathTargetEntry = target.entry;
        appr.longPathTargetPos = Position(target.x, target.y, target.z);
        appr.longPathExpiresMs = now + DC_LONG_PATH_TTL_MS;

        size_t const firstSegPts = path.segments.empty() ? 0 : path.segments.front().polyline.size();
        LOG_INFO("playerbots.dungeonclear",
                 "[DC:{}] path rebuilt -> {} ({}): segs={} firstSegPts={} complete={}{}",
                 bot->GetName(), target.name, how,
                 path.segments.size(), firstSegPts, path.complete,
                 path.reachable ? "" : (" UNREACHABLE: " + path.failureReason));

        if (path.reachable && path.complete)
        {
            appr.wayPlace = bot->GetPosition();
            appr.wayPlaceMapId = bot->GetMapId();
            appr.wayPlaceInstanceId = bot->GetInstanceId();
            appr.wayPlaceEntry = target.entry;
        }

        ctx->GetValue<uint32>(DcKey::CurrentHop)->Set(0u);

        // SEED the follower rather than flatly resetting it. For a route built
        // from the bot's own position the two are identical (SeedCursor early-
        // outs at segment 0 without a raycast); for an AUTHORED ANCHOR route,
        // whose segment 0 is a fixed world point, a flat reset aims the follower
        // at the route's START — which is how a BWL raid standing at Broodlord
        // was ordered back down the gauntlet to Vaelastrasz's chamber on every
        // rebuild, ~3Hz, for minutes. See DungeonPathFollower::SeedCursor.
        DungeonFollowerState& follower =
            ctx->GetValue<DungeonFollowerState&>(DcKey::FollowerState)->Get();
        DungeonPathFollower::SeedCursor(bot, path, follower);

        // Re-baseline the TTL-defer progress cursor to the freshly-seeded
        // follower so the first real advance reads as progress.
        appr.lastProgressSegmentIdx = follower.segmentIdx;
        appr.lastProgressPointIdx = follower.pointIdx;
    }


    // Rebuild the cached long-path when the boss entry changes or the TTL
    // expires. Idempotent — safe to call every Advance tick.
    //
    // The route is built here, on the map's thread, by ChunkedPathfinder::Build: one search of the server's. Its time is
    // the perf monitor's row "dungeon route" and the log's "route search" line.
    void EnsureLongPath(Player* bot, AiObjectContext* ctx, DcApproachState& appr,
                        DungeonBossInfo const& target)
    {
        uint32& cachedEntry = appr.longPathTargetEntry;
        uint32& expiresAt = appr.longPathExpiresMs;
        uint32 const now = getMSTime();

        // Mid-teleport (NearTeleportTo ack still pending), the bot's readable
        // position is the PRE-teleport one — any route built from it
        // starts in the wrong place (the post-Brazen wrong-direction sprint).
        // Wait the tick or two until the ack lands and the position is real.
        if (bot->IsBeingTeleported())
            return;

        // Is a (re)build due?
        bool const targetChanged = cachedEntry != target.entry;
        // The live boss relocated (pool/wandering boss) or its live position
        // just streamed in far from the static anchor the current path was
        // built toward — retarget early instead of walking a stale route the
        // full TTL. Only meaningful once a path actually exists (expiresAt!=0).
        Position const& builtToward = appr.longPathTargetPos;
        bool const moved = expiresAt != 0 &&
            builtToward.GetExactDist(Position(target.x, target.y, target.z)) >
                DC_LONG_PATH_RETARGET_DIST;

        // TTL rebuild, deferred while the follower is visibly progressing. The
        // three reasons the TTL is kept short are all now covered out-of-band:
        // live-boss drift by `moved` above, boss change by `targetChanged`, and
        // stuck recovery by the expiresAt=0 forced invalidations. So a bare TTL
        // expiry on a route the bot is actively walking only triggers a full
        // search and rebuild of a perfectly good path (and resets the
        // follower cursor). Honour the TTL only once forward progress has
        // stalled: while the cursor has advanced past the last baseline AND the
        // bot isn't position-stuck, treat the route as fresh and re-arm the
        // deadline from now. expiresAt==0 (no usable path yet) always rebuilds.
        DungeonFollowerState const& follower =
            ctx->GetValue<DungeonFollowerState&>(DcKey::FollowerState)->Get();
        bool const cursorAdvanced =
            follower.segmentIdx > appr.lastProgressSegmentIdx ||
            (follower.segmentIdx == appr.lastProgressSegmentIdx &&
             follower.pointIdx > appr.lastProgressPointIdx);
        bool const progressing = cursorAdvanced && appr.routeGlideWatch.stuckTicks == 0;
        bool const ttlPassed = expiresAt != 0 && now >= expiresAt;
        bool const expired = expiresAt == 0 || (ttlPassed && !progressing);

        if (!targetChanged && !expired && !moved)
        {
            // Not rebuilding this tick. If we deferred a lapsed TTL because the
            // bot is progressing, re-arm the deadline and roll the progress
            // baseline forward so the backstop measures the NEXT window and only
            // fires a full TTL after progress actually stalls.
            if (ttlPassed && progressing)
            {
                expiresAt = now + DC_LONG_PATH_TTL_MS;
                appr.lastProgressSegmentIdx = follower.segmentIdx;
                appr.lastProgressPointIdx = follower.pointIdx;
            }
            return;
        }

        Map* map = bot->GetMap();
        bool hasAnchorRoute = false;
        bool directRoute = false;
        if (map)
        {
            hasAnchorRoute = DungeonClearRouteRegistry::Get(target.mapId, map->GetDifficulty(),
                                                            target.entry) != nullptr;
            directRoute = !DisableMgr::IsPathfindingEnabled(map);
        }

        ChunkedPathfinder::Result built =
            ChunkedPathfinder::Build(bot, target.mapId, target.entry, target.x, target.y, target.z);
        InstallLongPath(bot, ctx, appr, target, std::move(built), now,
                        directRoute ? "sync (no pathfinding)" : hasAnchorRoute ? "sync (anchor route)" : "sync");
    }


    // The escort-spline stop primitives (StopActiveSplineGlide / HaltForHold)
    // now live in DcMovement, the single movement funnel. Call sites use
    // DcMovement::StopBot(bot, Stop::Hold) (the old HaltForHold), the
    // DcMoveTo funnel (which folds in the escort-conflict teardown), or
    // DcMovement::ResolveEscortConflict (a bare glide-kill before a non-move).

    // Face `unit` if we're meaningfully off-axis. One facing packet when needed,
    // none when already facing (the HasInArc guard keeps it idempotent across a
    // multi-second hold), so it is safe to call every hold tick. Used at the
    // pull's park-and-wait sites: a tank parked side-on to the pack it is about
    // to pull, or a party staring in random directions at camp, are instant bot
    // tells. Never call this mid-glide — facing packets on a moving bot cause
    // rubber-banding.
    void DcFaceIfNeeded(Player* bot, Unit* unit)
    {
        if (!bot || !unit || unit == bot || bot->HasInArc(CAST_ANGLE_IN_FRONT, unit))
            return;
        ServerFacade::instance().SetFacingTo(bot, unit);
    }

    // See the header for why a recall has to ask this before it hauls anyone home.
    bool DcInGroundEffect(AiObjectContext* ctx)
    {
        if (!ctx)
            return false;

        Aura* const aura = ctx->GetValue<Aura*>(DcKey::Stock::AreaDebuff)->Get();
        // Same staleness guard AvoidAoeAction applies to the same value: the read is
        // cached for a tick and the dynamic object can be gone inside it.
        return aura && !aura->IsRemoved() && !aura->IsExpired();
    }

    // See the header for why a rung whose destination is the ROUTE has to re-ask
    // this after its own trigger already answered it.
    bool PullOwnsTheTank(Player* bot, AiObjectContext* ctx, char const* rung)
    {
        if (!bot || !ctx)
            return false;

        DcPullContext const& pull = ctx->GetValue<DcPullContext&>(DcKey::PullContext)->Get();

        // A latched scripted row owns the tank outright, with no timing window:
        // the plan decides where it stands, walks and drags, and its destination
        // is never the boss. Unbounded is safe because the maneuver retires the
        // row as soon as its pack is off the party, whatever the combat flag says.
        bool const scriptedLatched = pull.scriptedStage >= 0;
        // Any other maneuver owns it for the bounded valve — long enough to cover
        // the legs, short enough that a wedged phase can never silence the run's
        // only driver forever.
        bool const midManeuver =
            pull.phase != DcPullPhase::Idle &&
            getMSTimeDiff(pull.phaseSince, getMSTime()) < DC_PULL_ADVANCE_STANDDOWN_MAX_MS;

        if (!scriptedLatched && !midManeuver)
            return false;

        // Logged because REACHING this line is itself the diagnosis: the trigger
        // stood this rung down and the engine ran it anyway off a stale basket.
        // If this line never appears again the race is closed; if it does, it names
        // the rung that would have driven the tank.
        DC_PULL_DEBUG("[DC:{}] {} stood down: a pull owns the tank (phase {}, "
                      "scripted stage {}) — already-queued basket",
                      bot->GetName(), rung ? rung : "route rung",
                      static_cast<uint32>(pull.phase), pull.scriptedStage);
        return true;
    }

}  // namespace DcActionShared

// Arbiter-funneled point move. The single seam through which DC actions issue a
// MovementAction::MoveTo: refuse while the run is paused (killing the
// queued-action race), drop a stale escort glide that would otherwise coast
// under the new move, then delegate. Same own-the-tick semantics as the inherited
// MoveTo. Lives here in Part 1; moves to DcActionShared with the file split.
bool DcMovementAction::DcMoveTo(uint32 mapId, float x, float y, float z, bool idle, bool react,
                                bool normal_only, bool exact_waypoint, MovementPriority priority,
                                bool lessDelay, bool backwards)
{
    if (!DcMovement::DcMovementAllowed(botAI))
        return false;
    DcMovement::ResolveEscortConflict(bot);

    // GROUND-SNAP THE DESTINATION Z.
    // DC hands out destinations whose z is not the floor height at that x/y: the
    // heal-reposition fallback interpolates x/y toward the target but carries the
    // TARGET's z (DcFollowerActions.cpp), ring/standoff candidates inherit their
    // anchor's z, and so on. Stock's path search wants a destination on the mesh —
    // before mod-playerbots #2747 SearchForBestPath took its fast path only within
    // 0.5yd of GetMapHeight and otherwise sampled three candidates and often
    // refused outright; the #2747 probe is more forgiving but still starts from the
    // point it is given. Snap here, once, so every DC caller gets a well-formed
    // destination instead of each fixing it by hand.
    //
    // Take only the SNAPPED Z, and only when the snap landed essentially under the
    // requested point — this must correct height, never relocate the destination. A
    // caller that asked for an exact waypoint gets its literal point untouched.
    //
    // The Z delta is capped deliberately. NavmeshSnap searches a 10yd VERTICAL extent,
    // so in stacked geometry (Steamvault's walkways over the pump room, any multi-level
    // instance) the nearest poly can belong to a different FLOOR — applying that would
    // silently retarget the move one storey off. The miss we are correcting is a
    // caller's z a yard or so off the local floor, so real corrections are small;
    // anything larger means the caller's z is probably the honest one and we leave
    // it alone.
    constexpr float kMaxSnapZCorrection = 3.0f;
    float destZ = z;
    if (!exact_waypoint)
    {
        NavmeshSnap::Result const snap = NavmeshSnap::Snap(bot, x, y, z, /*maxRadius*/ 5.0f);
        if (snap.ok && std::fabs(snap.x - x) < 1.0f && std::fabs(snap.y - y) < 1.0f &&
            std::fabs(snap.z - z) < kMaxSnapZCorrection)
            destZ = snap.z;
    }

    bool const moved = MoveTo(mapId, x, y, destZ, idle, react, normal_only, exact_waypoint, priority, lessDelay,
                              backwards);
    if (moved)
        DcWayPull::Heard(botAI);

    // NO RETRY ON REFUSAL. This seam used to re-issue a refused move as an
    // exact_waypoint, to defeat a pre-#2747 stock bug (SearchForBestPath seeded
    // `min_length` from a FAILED first attempt and then refused a perfectly good
    // nearby destination forever — Xomja refused 45x at 1.7yd). But exact_waypoint
    // bypasses path search and goes straight to DoMovePoint, and a Player always
    // gets PATHFIND_NORMAL — so where there is no poly under the destination the
    // bot is walked there in a straight line, through whatever is between. Live,
    // that was the whole Blackwing Lair ceiling clip (tp-20260828-171530-1, 5 of 5
    // runs): a heal-reposition point at the drake hall's z, refused by stock —
    // correctly — and then forced by the retry, putting healers inside a 14-mob
    // formation 24.8yd overhead. A same-level band plus a reachability probe
    // narrowed it, but the mechanism is a geometry override at heart, and on #2747
    // (no SearchForBestPath to defeat, and the exact_waypoint bypass returns true
    // for any destination further than 0.01yd) it would rescue EVERY no-route
    // refusal. So a refusal now stands. The fix for a caller handing out unroutable
    // destinations is at the caller, and the line below is where it shows.

    // A refused move that leaves the bot STANDING STILL is the signature behind every
    // "follower stranded at a fixed spot" deadlock we have chased, and the logs never
    // said which of stock MoveTo's several early-outs did the refusing — so the cause
    // stayed a guess across multiple fix attempts. Name it. A refusal while the bot is
    // already walking is normal (the duplicate/arbiter guards reject a re-issue), so
    // only the standing-still case is worth a line. These are protected members of
    // MovementAction, which we derive from, so no core change is needed. Note the
    // guards are re-evaluated here: cheap, but they are a SECOND read, so treat a
    // disagreement with the real call as a timing artifact rather than a lie. The
    // cases are in stock's own order of evaluation, arrival first because it is the
    // one that is not a refusal at all.
    if (!moved && !bot->isMoving())
    {
        char const* why;
        if (bot->GetExactDist(x, y, destZ) < DC_PB_CONFIG(TargetPosRecalcDistance, targetPosRecalcDistance))
            // #2747's MoveTo2 stops the bot and reports false inside
            // TargetPosRecalcDistance of the destination. Arrival, not a wedge.
            why = "already at the destination (inside TargetPosRecalcDistance — stock stops "
                  "and reports false; this is arrival, not a wedge)";
        else if (!IsMovingAllowed())
            why = "IsMovingAllowed=false (CanMove: rooted/charmed/frozen/stunned, a "
                  "CONTROLLED motion slot, or being teleported)";
        else if (DcMoveDeferred(priority))
            why = "deferred by the movement arbiter (an equal-or-higher priority move "
                  "still holds — this one is being starved)";
        else if (IsDuplicateMove(x, y, destZ))
            why = "IsDuplicateMove (same destination re-issued inside maxWaitForMove)";
        else
            why = "no route / other — stock found no path it would walk to this "
                  "destination, and DC no longer overrides that";
        // Report the z actually attempted (post-snap) plus the raw request, so a
        // destination the snap moved is still traceable back to its caller.
        DC_PULL_TRACE("[DC:{}] move REFUSED and not moving -> {} (dest {:.1f},{:.1f},{:.1f} "
                      "[requested z {:.1f}] at {:.1f}yd, prio={})",
                      bot->GetName(), why, x, y, destZ, z, bot->GetExactDist(x, y, destZ),
                      static_cast<uint32>(priority));
    }
    return moved;
}

bool DcMovementAction::FindStandoffPoint(Map* map, Position const& center, float ringRadius,
                                         float maxRadius, float& x, float& y, float& z,
                                         Position const* leashCenter, float leashRadius)
{
    if (!map)
        return false;

    float const cx = center.GetPositionX();
    float const cy = center.GetPositionY();
    float const cz = center.GetPositionZ();

    // Ring of standoff points around the center, ordered bot-side first (shortest
    // reposition / most likely to round the same corner). Take the first that
    // snaps, sits within maxRadius, has LOS to the center, and is reachable.
    std::vector<Position> const cands =
        DungeonClearMath::StandoffCandidates(center, bot->GetPosition(), ringRadius,
                                             /*ringPoints*/ 7);

    constexpr float kEyeBump = 2.0f;  // eye height for the LOS ray (cf. ChordClear)
    for (Position const& c : cands)
    {
        NavmeshSnap::Result const snap =
            NavmeshSnap::Snap(map, c.GetPositionX(), c.GetPositionY(), cz, 8.0f);
        if (!snap.ok)
            continue;

        float const sdx = snap.x - cx;
        float const sdy = snap.y - cy;
        if (std::sqrt(sdx * sdx + sdy * sdy) > maxRadius)
            continue;

        // Never a standoff in a persistent hazard: a regroup or heal reposition
        // is somewhere the bot will STAND, which is exactly what PointIsHot is
        // for (the BRD Iron Hall's statues, where this used to park healers).
        if (DcHazard::PointIsHot(bot, snap.x, snap.y, snap.z))
            continue;

        if (leashCenter &&
            !HealLeashRegistry::WithinLeash(leashCenter->GetPositionX(),
                                            leashCenter->GetPositionY(), leashRadius,
                                            snap.x, snap.y))
            continue;

        if (!map->isInLineOfSight(snap.x, snap.y, snap.z + kEyeBump, cx, cy,
                                  cz + kEyeBump, bot->GetPhaseMask(),
                                  LINEOFSIGHT_CHECK_VMAP,
                                  VMAP::ModelIgnoreFlags::Nothing))
            continue;

        PathGenerator gen(bot);
        gen.CalculatePath(snap.x, snap.y, snap.z, /*forceDest*/ false);
        if (gen.GetPathType() != PATHFIND_NORMAL)
            continue;

        x = snap.x;
        y = snap.y;
        z = snap.z;
        return true;
    }
    return false;
}

// The shared "DcGlideDriver". One tick of a continuous escort-spline glide along
// a cached route toward its end, with the full wedge / off-path / ride / jump /
// rejoin / spline / fallback ladder. This is the un-instrumented sibling of
// DcAdvanceAction's Tier-B/C effect handlers (which route the same sequence
// through the pure DecideApproach kernel for replay capture); the door walk-in
// driver, which needs no boss-engage observation, calls this directly instead of
// hand-cloning the machinery. Pure movement — the caller owns stall/park
// bookkeeping via the returned outcome.
DcMovementAction::GlideOutcome DcMovementAction::DriveGlideToEnd(
    ChunkedPathfinder::Result const& path, DungeonFollowerState& follower,
    DcApproachState& appr, DcProgressWatchdog& wedgeWatch, uint32 mapId, char const* tag)
{
    // --- Progress-aware wedge detection, sampled BEFORE NextHop so a recovery
    // re-anchor lands before the hop is computed. Narrow, descending walkways
    // micro-stop the glide; the ride-guard below tolerates a momentary
    // isMoving()==false, so count only genuine no-progress-WHILE-MOVING ticks. On
    // a wedge, halt the stuck spline and re-anchor the cursor onto the nearest
    // forward route point; the fresh NextHop + spline issue below restart the
    // glide from a standstill. ---
    {
        Position const cur(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        bool const lastPosValid =
            appr.lastPos.m_positionX != 0.0f || appr.lastPos.m_positionY != 0.0f ||
            appr.lastPos.m_positionZ != 0.0f;
        float const moved = lastPosValid ? cur.GetExactDist(appr.lastPos) : 0.0f;
        uint32 const wedgeTicks =
            wedgeWatch.TickDisplacement(lastPosValid && bot->isMoving(), moved, DC_STUCK_DISPLACEMENT);
        appr.lastPos = cur;

        if (wedgeTicks >= DC_STUCK_TICK_LIMIT)
        {
            LOG_DEBUG("playerbots.dungeonclear",
                      "[DC:{}] {} wedged ({} ticks) -> halt + re-anchor",
                      bot->GetName(), tag, wedgeTicks);
            wedgeWatch.stuckTicks = 0;
            DcMovement::ResolveEscortConflict(bot);
            DungeonPathFollower::Resnap(bot, path, follower);
        }
    }

    // --- Off-path recovery (knockback / follower bump): re-anchor onto the
    // existing polyline, or (Resnap failed) invalidate the cached path and tell
    // the caller to park. ---
    if (DungeonPathFollower::IsOffPath(bot, path, follower) &&
        follower.offPathTicks >= DungeonPathFollower::OFF_PATH_TICK_LIMIT)
    {
        if (!DungeonPathFollower::Resnap(bot, path, follower))
        {
            DcMovement::ResolveEscortConflict(bot);
            appr.longPathExpiresMs = 0;
            follower = DungeonFollowerState{};
            return GlideOutcome::OffPathLost;
        }
    }

    DungeonPathFollower::Hop hop = DungeonPathFollower::NextHop(bot, path, follower);
    if (hop.isDone)
        return GlideOutcome::ReachedEnd;

    // --- The two RAMP guards DcAdvanceAction's ladder carries and this sibling
    // did not. Both failure modes are the follower cursor's, not the tank rung's,
    // so they belong here too; the door walk-in walks the same ramps.
    //
    // (1) Stranded cursor. Recast rasterizes an incline into plateaus, so a route
    // point on a ramp routinely floats a couple of yards off the collision floor
    // the bot stands on. Arrive under it and NextHop can never advance: the wedge
    // detector above fires, Resnap searches forward FROM THE CURSOR and considers
    // the cursor point itself first — which, being within POINT_REACHED
    // horizontally, is the nearest candidate — so it re-picks the same point, and
    // the glide is re-issued at a point the bot is standing beneath. Forever.
    // Step past it, exactly as the tank ladder does.
    //
    // (2) Hop behind the bot. RouteDeviation is PERPENDICULAR, so a bot carried
    // along its own corridor past the cursor reads a small deviation with its hop
    // behind it, and the off-line rejoin below then walks it BACKWARD to that hop.
    // Direction, not distance: a hop behind is never worth walking to, the route
    // is one-way. ---
    if (!hop.isJump)
    {
        G3D::Vector3 skipped;
        if (DungeonPathFollower::SkipStrandedPoint(bot, path, follower, skipped))
        {
            LOG_INFO("playerbots.dungeonclear",
                     "[DC:{}] {} stranded cursor: standing {:.1f}yd under/over route point "
                     "({:.1f},{:.1f},{:.1f}) -> skipped to seg {} pt {}",
                     bot->GetName(), tag, bot->GetPositionZ() - skipped.z,
                     skipped.x, skipped.y, skipped.z, follower.segmentIdx, follower.pointIdx);
            hop = DungeonPathFollower::NextHop(bot, path, follower);
            if (hop.isDone)
                return GlideOutcome::ReachedEnd;
        }

        if (!hop.isJump && DungeonPathFollower::HopIsBehind(bot, path, follower, hop))
        {
            bool moved = false;
            bool const reanchored = DungeonPathFollower::Resnap(bot, path, follower, &moved);
            LOG_DEBUG("playerbots.dungeonclear",
                      "[DC:{}] {} re-anchor: next hop is behind the bot -> {}",
                      bot->GetName(), tag,
                      !reanchored ? "Resnap failed, falling through"
                      : moved     ? "Resnapped + refetched hop"
                                  : "Resnap held the same cursor");
            if (reanchored && moved)
            {
                hop = DungeonPathFollower::NextHop(bot, path, follower);
                if (hop.isDone)
                    return GlideOutcome::ReachedEnd;
            }
            // Same fixed point guard (1) above already documents for the STRANDED
            // cursor: Resnap considers the cursor point itself first, so once the
            // next route point is farther off than the passed one it re-picks the
            // cursor forever. The stranded case got SkipStrandedPoint; the behind
            // case had no escape at all and simply looped. Retire the passed point.
            else if (!moved)
            {
                G3D::Vector3 passed;
                if (DungeonPathFollower::SkipPassedPoint(path, follower, passed))
                {
                    LOG_DEBUG("playerbots.dungeonclear",
                              "[DC:{}] {} re-anchor: hop still behind -> retiring passed point "
                              "({:.1f},{:.1f},{:.1f}), cursor now seg {} pt {}",
                              bot->GetName(), tag, passed.x, passed.y, passed.z,
                              follower.segmentIdx, follower.pointIdx);
                    hop = DungeonPathFollower::NextHop(bot, path, follower);
                    if (hop.isDone)
                        return GlideOutcome::ReachedEnd;
                }
            }
        }
    }

    // --- Leave an in-flight escort glide alone, INCLUDING across a momentary
    // isMoving()==false flicker: the ACTIVE escort generator type alone is the
    // "spline still travelling" signal (the core pops it the instant the spline
    // finishes), and the wedge detector above is what catches a genuinely stalled
    // spline. A wedge recovery just above may have halted the escort, in which
    // case we fall through and re-issue. ---
    MotionMaster* mm = bot->GetMotionMaster();
    if (mm && mm->GetCurrentMovementGeneratorType() == ESCORT_MOTION_TYPE)
        return GlideOutcome::Riding;
    if (!IsMovingAllowed())
        return GlideOutcome::Blocked;

    // A jump leg en route (drop-down corridor) — arc it.
    if (hop.isJump)
    {
        JumpTo(mapId, hop.point.x, hop.point.y, hop.point.z, MovementPriority::MOVEMENT_NORMAL);
        return GlideOutcome::Moved;
    }

    // Re-entry leg must be a GENERATED path: if a bump left the bot off the
    // corridor, the escort spline's opening straight leg back to the route clips
    // wall corners. Rejoin via PathGenerator (MoveTo) while off the line; the
    // glide resumes once RouteDeviation drops back under the on-corridor threshold.
    //
    // The vertical half is the module's documented metric-mismatch repeat
    // offender and this sibling was missing it: RouteDeviation is 2D-only, so a
    // bot on a different floor directly under or over its route reads deviation
    // ~= 0 and would let a STRAIGHT escort spline launch through the floor or
    // ceiling. Same DC_CORRIDOR_Z_BAND test DcAdvanceAction::FillHopObs applies.
    float const deviation = DungeonPathFollower::RouteDeviation(bot, path, follower);
    std::optional<G3D::Vector3> const curPt = DungeonPathFollower::CurrentPoint(path, follower);
    bool const vertOff = curPt.has_value() &&
                         std::fabs(bot->GetPositionZ() - curPt->z) > DC_CORRIDOR_Z_BAND;
    if (deviation > DungeonPathFollower::OFF_PATH_THRESHOLD || vertOff)
    {
        // A rejoin that comes no nearer to its route point is lost, like a failed
        // Resnap: the caller rebuilds the route from where the bot stands (the
        // leave) or parks and reports (the door walk-in). Re-issuing it held two
        // walk-outs 7-10yd off one point for the whole walk (dungeons WD3 review).
        constexpr float kRejoinMinClose = 0.5f;
        constexpr uint32 kRejoinStallMs = 6000;
        float const gap = bot->GetExactDist(hop.point.x, hop.point.y, hop.point.z);
        uint32 const rejoinKey = (follower.segmentIdx << 16) | follower.pointIdx;
        if (!wedgeWatch.TickRejoin(rejoinKey, gap, kRejoinMinClose, getMSTime(), kRejoinStallMs))
        {
            LOG_INFO("playerbots.dungeonclear",
                     "[DC:{}] {} off-line {:.1f}yd: no nearer to route point ({:.1f},{:.1f},{:.1f}) "
                     "(seg {} pt {}) for {}s from ({:.1f},{:.1f},{:.1f}) -> route lost",
                     bot->GetName(), tag, deviation, hop.point.x, hop.point.y, hop.point.z, follower.segmentIdx,
                     follower.pointIdx, kRejoinStallMs / IN_MILLISECONDS, bot->GetPositionX(), bot->GetPositionY(),
                     bot->GetPositionZ());
            wedgeWatch.EndRejoin();
            DcMovement::ResolveEscortConflict(bot);
            appr.longPathExpiresMs = 0;
            follower = DungeonFollowerState{};
            return GlideOutcome::OffPathLost;
        }
        bool const rejoining = DcMoveTo(mapId, hop.point.x, hop.point.y, hop.point.z,
                                        /*idle*/ false, /*react*/ false, /*normal_only*/ false,
                                        /*exact_waypoint*/ false, MovementPriority::MOVEMENT_NORMAL);
        LOG_DEBUG("playerbots.dungeonclear",
                  "[DC:{}] {} off-line {:.1f}yd (vertOff={}) -> rejoining route via "
                  "generated path (seg {} pt {}, {:.1f}yd to it, moved={})",
                  bot->GetName(), tag, deviation, vertOff, follower.segmentIdx, follower.pointIdx, gap, rejoining);
        return GlideOutcome::Moved;
    }
    wedgeWatch.EndRejoin();

    // Continuous escort spline along the upcoming polyline run — linear, wall-safe,
    // no per-point stops. SplinePath owns the stand-up / cast-interrupt /
    // MoveSplinePath ritual + LastMovement record and refuses a <2-point window.
    std::vector<G3D::Vector3> const window =
        DungeonPathFollower::BuildSplineWindow(bot, path, follower);
    Movement::PointsArray points(window.begin(), window.end());
    if (DcMovement::SplinePath(botAI, points))
    {
        LOG_DEBUG("playerbots.dungeonclear",
                  "[DC:{}] {} spline: {} pts (seg {} pt {})",
                  bot->GetName(), tag, points.size(), follower.segmentIdx, follower.pointIdx);
        return GlideOutcome::Moved;
    }

    // Window < 2 points (lone anchor tail): short single-hop fallback.
    DcMoveTo(mapId, hop.point.x, hop.point.y, hop.point.z,
             /*idle*/ false, /*react*/ false, /*normal_only*/ false,
             /*exact_waypoint*/ false, MovementPriority::MOVEMENT_NORMAL);
    return GlideOutcome::Moved;
}
