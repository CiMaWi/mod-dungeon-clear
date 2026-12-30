/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcLeftBehind.h"

#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/DcPullContext.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcCombatFlag.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeftBehindRules.h"
#include "Ai/Dungeon/DungeonClear/Util/DcNoFight.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"

#include <algorithm>
#include <cstddef>
#include <string>

#include "AiObjectContext.h"
#include "Engine.h"
#include "EventLog.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "MotionMaster.h"
#include "PathGenerator.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "StringFormat.h"
#include "Timer.h"

namespace
{
    using DcLeftBehindRules::Stretch;

    PlayerbotAI* OwnerOf(Player* leader, Player*& owner)
    {
        owner = DcLeaderSignal::FindRunOwner(leader);
        PlayerbotAI* ai = owner && owner->GetMap() == leader->GetMap() ? GET_PLAYERBOT_AI(owner) : nullptr;
        if (!ai)
        {
            owner = leader;
            ai = GET_PLAYERBOT_AI(leader);
        }
        return ai;
    }

    void WriteRow(Player* owner, PlayerbotAI* ownerAI, DcRunState const& run, DcLeftBehindRules::End end,
                  uint32 seconds)
    {
        Map* const map = owner->GetMap();
        if (!map)
            return;
        EventLog::DungeonRun(owner, run.runMap ? run.runMap : map->GetId(), DcLeftBehindRules::EndWord(end),
                             DcActionShared::RunPoint(ownerAI, map), seconds);
    }

    // The stretch ends (the member inside, another stray, the gate passed): its row when the rule acted in it.
    void EndStretch(Player* leader, Player* owner, PlayerbotAI* ownerAI, DcRunState& run, uint32 now)
    {
        Stretch& st = run.leftBehind;
        if (DcLeftBehindRules::RowDue(st))
        {
            uint32 const seconds = getMSTimeDiff(st.startMs, now) / IN_MILLISECONDS;
            WriteRow(owner, ownerAI, run, DcLeftBehindRules::EndOf(st), seconds);
            LOG_INFO("playerbots.dungeonclear", "[DC:{}] left-behind: the wait ended after {}s ({}, {} step(s) back)",
                     leader->GetName(), seconds, DcLeftBehindRules::EndWord(DcLeftBehindRules::EndOf(st)),
                     st.walkBacks);
        }
        st = Stretch{};
    }

    // The member's AI as it stands in the silence (WD20-i: no line of its own): its engine, its target, the action
    // its engine last tried, its motion, and the DC follow's own inputs.
    std::string StateOf(Player* member)
    {
        PlayerbotAI* const ai = GET_PLAYERBOT_AI(member);
        if (!ai)
            return "no ai";
        char const* engine = "other";
        switch (ai->GetState())
        {
            case BOT_STATE_COMBAT:
                engine = "combat";
                break;
            case BOT_STATE_NON_COMBAT:
                engine = "non-combat";
                break;
            case BOT_STATE_DEAD:
                engine = "dead";
                break;
            default:
                break;
        }
        AiObjectContext* const ctx = ai->GetAiObjectContext();
        auto unitWord = [member](Unit* u) -> std::string
        {
            if (!u)
                return "none";
            return Acore::StringFormat("{} ({}, {:.0f}yd{}{})", u->GetName(), u->IsAlive() ? "alive" : "dead",
                                       member->GetDistance(u), u->IsInCombat() ? ", in combat" : "",
                                       u->GetVictim() ? ", has a victim" : "");
        };
        Unit* const target = ctx->GetValue<Unit*>("current target")->Get();
        Player* const tank = ctx->GetValue<Player*>(DcKey::PartyTank)->Get();
        Engine* const current = ai->GetCurrentEngine();
        Position camp;
        bool passive = false;
        bool const campHold = DcLeaderSignal::GetLeaderCampHold(member, camp, passive);
        DcPullContext const& pull = ctx->GetValue<DcPullContext&>(DcKey::PullContext)->Get();
        return Acore::StringFormat(
            "engine {} target {} victim {} last tried '{}' motion {} sit {} casting {} dc {} party tank {} ({:.0f}yd, "
            "followed {}) camp hold {} ({:.0f}yd, recall closest {:.1f}, stood down {}) party engaged {}",
            engine, unitWord(target), unitWord(member->GetVictim()), current ? current->GetLastTried() : "",
            static_cast<uint32>(member->GetMotionMaster()->GetCurrentMovementGeneratorType()), member->IsSitState(),
            member->IsNonMeleeSpellCast(false), ai->HasStrategy("dungeon clear", BOT_STATE_NON_COMBAT),
            tank ? tank->GetName() : "none", tank ? member->GetDistance(tank) : 0.0f,
            !ctx->GetValue<ObjectGuid>(DcKey::FollowedTank)->Get().IsEmpty(), campHold,
            campHold ? member->GetDistance(camp) : 0.0f, pull.campHoldClosest, pull.campHoldRunaway,
            DcCombatFlag::AnyPartyEngagement(member));
    }

    // Where the leader's step back ends: `yards` along the generated path towards the member (WD20-ii run 1: a point
    // on the leader's breadcrumbs or the straight line left the leader where it stood at 54-56 yd, four steps in a row;
    // the path is the walk a player would take back). One path build per step, at most kMaxWalkBacks per stretch.
    Position StepPoint(Player* leader, Player* member, float yards)
    {
        PathGenerator path(leader);
        path.CalculatePath(member->GetPositionX(), member->GetPositionY(), member->GetPositionZ(), false);
        Movement::PointsArray const& pts = path.GetPath();
        if (!(path.GetPathType() & PATHFIND_NOPATH) && pts.size() >= 2)
        {
            float along = 0.0f;
            for (std::size_t i = 1; i < pts.size(); ++i)
            {
                G3D::Vector3 const& from = pts[i - 1];
                G3D::Vector3 const& to = pts[i];
                float const seg = (to - from).length();
                if (along + seg >= yards && seg > 0.001f)
                {
                    G3D::Vector3 const at = from + (to - from) * ((yards - along) / seg);
                    return Position(at.x, at.y, at.z);
                }
                along += seg;
            }
            G3D::Vector3 const& last = pts.back();
            return Position(last.x, last.y, last.z);
        }
        float const gap = leader->GetExactDist(member);
        float const t = gap > 0.1f ? std::min(1.0f, yards / gap) : 0.0f;
        return Position(leader->GetPositionX() + (member->GetPositionX() - leader->GetPositionX()) * t,
                        leader->GetPositionY() + (member->GetPositionY() - leader->GetPositionY()) * t,
                        leader->GetPositionZ() + (member->GetPositionZ() - leader->GetPositionZ()) * t);
    }

    // The resume (DcLeftBehindRules::StaleOf): what keeps an idle member's own walk from running. A stale attack is
    // ended the way the stock `drop target` ends one (attack stopped, target cleared, the non-combat engine); a camp
    // recall stood down as a runaway is re-armed as a new recall is. Its own walk runs on its next tick. A member
    // eating or drinking is left alone: it rises and follows by itself.
    DcLeftBehindRules::Stale StaleOf(Player* member, PlayerbotAI* ai)
    {
        DcLeftBehindRules::Member m;
        m.inCombat = member->IsInCombat();
        m.combatEngine = ai->GetState() == BOT_STATE_COMBAT;
        m.hasVictim = member->GetVictim() != nullptr;
        m.recallStoodDown =
            ai->GetAiObjectContext()->GetValue<DcPullContext&>(DcKey::PullContext)->Get().campHoldRunaway;
        return DcLeftBehindRules::StaleOf(m);
    }

    void RearmCampRecall(PlayerbotAI* ai)
    {
        DcPullContext& pull = ai->GetAiObjectContext()->GetValue<DcPullContext&>(DcKey::PullContext)->Get();
        pull.campHoldRunaway = false;
        pull.campHoldClosest = 0.0f;
        pull.campHoldBest = 0.0f;
    }

    void EndStaleAttack(Player* member, PlayerbotAI* ai)
    {
        member->AttackStop();
        member->InterruptSpell(CURRENT_AUTOREPEAT_SPELL);
        member->SetTarget();
        ai->GetAiObjectContext()->GetValue<Unit*>(DcKey::Stock::CurrentTarget)->Set(nullptr);
        ai->ChangeEngine(BOT_STATE_NON_COMBAT);
    }
}

namespace DcLeftBehind
{
    Move OnWait(Player* leader, AiObjectContext* context, DcPartyState::SpreadGate const& gate, Position& stepTo)
    {
        if (!leader || !context || !leader->IsAlive())
            return Move::None;
        // Held by a creature nobody can reach, the party goes back to rest out of its reach (dungeons WF1b).
        if (bool riding = false; DcNoFight::StepBack(leader, stepTo, riding))
            return riding ? Move::Riding : Move::Step;
        Player* owner = nullptr;
        PlayerbotAI* const ownerAI = OwnerOf(leader, owner);
        Group* const group = leader->GetGroup();
        if (!ownerAI || !group)
            return Move::None;
        DcRunState& run = DcRun::Of(ownerAI);
        if (!run.enabled)
            return Move::None;
        Stretch& st = run.leftBehind;
        uint32 const now = std::max<uint32>(getMSTime(), 1u);
        if (st.member && getMSTimeDiff(st.seenMs, now) > DcLeftBehindRules::kStaleMs)
            st = Stretch{};

        // The farthest bot member outside the gate, measured as the gate measures it (DcPartyState::IsPartyReady).
        Player* stray = nullptr;
        float strayDist = 0.0f;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const member = ref->GetSource();
            if (!member || member == leader || !member->IsInWorld() || !member->IsAlive() ||
                member->GetMap() != leader->GetMap() || member->GetVehicle() || !GET_PLAYERBOT_AI(member) ||
                DcPartyState::WaitsByOrder(leader, member))
                continue;
            float const dist = gate.anchor ? member->GetDistance(*gate.anchor) : leader->GetDistance(member);
            if (dist > gate.maxSpread && dist > strayDist)
            {
                stray = member;
                strayDist = dist;
            }
        }
        if (!stray)
        {
            EndStretch(leader, owner, ownerAI, run, now);
            return Move::None;
        }
        uint64 const raw = stray->GetGUID().GetRawValue();
        if (st.member != raw)
        {
            EndStretch(leader, owner, ownerAI, run, now);
            st.member = raw;
            st.startMs = now;
        }
        st.seenMs = now;

        bool const anchorEngaged = DcCombatFlag::IsEngaged(leader);
        bool const moving = stray->isMoving();
        bool const inCombat = stray->IsInCombat();
        st.idleSinceMs = DcLeftBehindRules::NextIdleSince(st.idleSinceMs, !moving && !inCombat, anchorEngaged, now);
        if (DcLeftBehindRules::StepInFlight(st, leader->isMoving(), now))
            return Move::Riding;

        DcLeftBehindRules::Stray s;
        s.distToTank = strayDist;
        s.gateSpread = gate.maxSpread;
        s.moving = moving;
        s.inCombat = inCombat;
        s.idleMs = st.idleSinceMs ? getMSTimeDiff(st.idleSinceMs, now) : 0;
        // A camp-anchored gate measures from the camp: the leader's step would not close it.
        s.walkBacks = gate.anchor ? DcLeftBehindRules::kMaxWalkBacks : st.walkBacks;
        s.sinceWalkBackMs = st.stepMs ? getMSTimeDiff(st.stepMs, now) : UINT32_MAX;

        // The wait's trace while its idle clock runs (one line per tick of a stretch the bound ends at the latest;
        // DEBUG: a scenario overlay turns it on).
        if (st.idleSinceMs)
        {
            Position const from = gate.anchor ? *gate.anchor : leader->GetPosition();
            LOG_DEBUG("playerbots.dungeonclear",
                     "[DC:{}] left-behind: waiting on {} ({:.0f}yd from the {} at ({:.1f},{:.1f},{:.1f}) / gate "
                     "{:.0f}, {:.0f}yd from the leader, idle {}s, resumed {}; {})",
                     leader->GetName(), stray->GetName(), strayDist, gate.anchor ? "camp" : "leader",
                     from.GetPositionX(), from.GetPositionY(), from.GetPositionZ(), gate.maxSpread,
                     leader->GetDistance(stray), s.idleMs / IN_MILLISECONDS, st.resumed, StateOf(stray));
        }

        switch (DcLeftBehindRules::Decide(s, anchorEngaged))
        {
            case DcLeftBehindRules::Act::ResumeFollow:
                if (!st.resumed)
                {
                    st.resumed = true;
                    // Every idle member outside the gate with a stale attack, the farthest first (a party's members
                    // stood together behind the one the clock follows).
                    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                    {
                        Player* const member = ref->GetSource();
                        PlayerbotAI* const ai = member && member != leader ? GET_PLAYERBOT_AI(member) : nullptr;
                        if (!ai || !member->IsInWorld() || !member->IsAlive() ||
                            member->GetMap() != leader->GetMap() || member->GetVehicle() || member->isMoving() ||
                            DcPartyState::WaitsByOrder(leader, member))
                            continue;
                        float const dist =
                            gate.anchor ? member->GetDistance(*gate.anchor) : leader->GetDistance(member);
                        if (dist <= gate.maxSpread)
                            continue;
                        DcLeftBehindRules::Stale const stale = StaleOf(member, ai);
                        LOG_INFO("playerbots.dungeonclear",
                                 "[DC:{}] left-behind: resume {} ({:.0f}yd / gate {:.0f}, idle {}s; {}){}{}",
                                 leader->GetName(), member->GetName(), dist, gate.maxSpread,
                                 s.idleMs / IN_MILLISECONDS, StateOf(member),
                                 stale.attack ? " -> stale attack ended" : "",
                                 stale.recall ? " -> stood-down camp recall re-armed" : "");
                        if (stale.attack)
                            EndStaleAttack(member, ai);
                        if (stale.recall)
                            RearmCampRecall(ai);
                    }
                }
                return Move::None;
            case DcLeftBehindRules::Act::WalkBack:
            {
                float const yards = DcLeftBehindRules::WalkBackYards(strayDist, gate.maxSpread);
                if (yards <= 0.0f)
                    return Move::None;
                stepTo = StepPoint(leader, stray, yards);
                ++st.walkBacks;
                st.stepMs = now;
                LOG_INFO("playerbots.dungeonclear",
                         "[DC:{}] left-behind: walking back {:.0f}yd to {} (step {} of {}; {:.0f}yd / gate {:.0f}, "
                         "idle {}s, from ({:.1f},{:.1f},{:.1f}) to ({:.1f},{:.1f},{:.1f}); {})",
                         leader->GetName(), yards, stray->GetName(), st.walkBacks, DcLeftBehindRules::kMaxWalkBacks,
                         strayDist, gate.maxSpread, s.idleMs / IN_MILLISECONDS, leader->GetPositionX(),
                         leader->GetPositionY(), leader->GetPositionZ(), stepTo.GetPositionX(), stepTo.GetPositionY(),
                         stepTo.GetPositionZ(), StateOf(stray));
                return Move::Step;
            }
            default:
                return Move::None;
        }
    }

    void OnReady(Player* leader)
    {
        if (!leader)
            return;
        Player* owner = nullptr;
        PlayerbotAI* const ownerAI = OwnerOf(leader, owner);
        if (!ownerAI)
            return;
        DcRunState& run = DcRun::Of(ownerAI);
        if (!run.leftBehind.member)
            return;
        uint32 const now = std::max<uint32>(getMSTime(), 1u);
        // Ended out of the leader's sight (a fight): dropped without a row, as in OnWait
        if (getMSTimeDiff(run.leftBehind.seenMs, now) > DcLeftBehindRules::kStaleMs)
            run.leftBehind = Stretch{};
        else
            EndStretch(leader, owner, ownerAI, run, now);
    }

    void OnBound(Player* owner, PlayerbotAI* ownerAI, uint32_t waitedS)
    {
        if (!owner || !ownerAI)
            return;
        DcRunState& run = DcRun::Of(ownerAI);
        // Only a wait on a member idle outside the gate is a member left behind: the recovery also fires on a run
        // that made no progress with a member still walking (WD20-ii run 2, ws-47-2-r3: 26 yd, moving, 0 s waited).
        if (run.leftBehind.member && run.leftBehind.idleSinceMs)
            WriteRow(owner, ownerAI, run, DcLeftBehindRules::End::Bound, waitedS);
        run.leftBehind = Stretch{};
    }
}
