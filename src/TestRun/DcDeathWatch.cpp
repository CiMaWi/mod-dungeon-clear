/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "TestRun/DcDeathWatch.h"

#include <atomic>
#include <mutex>
#include <unordered_map>

#include "Creature.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "SpellInfo.h"
#include "Timer.h"
#include "UnitScript.h"

namespace
{
    struct Watched
    {
        // The spell whose damage was just worked out, taken by the hit of its kind that follows. The periodic hook also
        // runs for heals, and a damage shield's hit passes no spell hook: without the kind, the shield took the heal's.
        uint32 pendingSpell = 0;
        DamageEffectType pendingType = NODAMAGE;
        std::string pendingName;
        DcDeathWatch::Death last;   // the last hit
    };

    std::mutex mutex;
    std::unordered_map<ObjectGuid, Watched> watched;
    DcDeathWatch::DeathList deaths;
    // Every hit in the world passes the hooks; without a test run they end at this read.
    std::atomic<bool> watching{false};

    // The watched row of a unit. Call with the mutex held.
    Watched* Find(Unit const* unit)
    {
        auto const it = watched.find(unit->GetGUID());
        return it == watched.end() ? nullptr : &it->second;
    }

    bool Skip(Unit const* unit)
    {
        return !watching.load(std::memory_order_relaxed) || !unit || !unit->IsPlayer();
    }

    char const* BlowName(DamageEffectType type)
    {
        switch (type)
        {
            case DIRECT_DAMAGE:
                return "melee";
            case SPELL_DIRECT_DAMAGE:
                return "spell";
            case DOT:
                return "periodic";
            case SELF_DAMAGE:
                return "environment";
            default:
                return "other";
        }
    }

    class DungeonClearDeathWatchScript : public UnitScript
    {
    public:
        DungeonClearDeathWatchScript()
            : UnitScript("DungeonClearDeathWatchScript", true, {
                UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN,
                UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK,
                UNITHOOK_ON_DAMAGE_TAKEN,
                UNITHOOK_ON_UNIT_DEATH
            }) {}

        void ModifySpellDamageTaken(Unit* target, Unit* /*attacker*/, int32& /*damage*/,
                                    SpellInfo const* spellInfo) override
        {
            NoteSpell(target, spellInfo, SPELL_DIRECT_DAMAGE);
        }

        void ModifyPeriodicDamageAurasTick(Unit* target, Unit* /*attacker*/, uint32& /*damage*/,
                                           SpellInfo const* spellInfo) override
        {
            NoteSpell(target, spellInfo, DOT);
        }

        void OnDamageTaken(Unit* /*attacker*/, Unit* victim, uint32 /*damage*/, uint32 /*absorbed*/,
                           SpellSchoolMask /*schoolMask*/, DamageEffectType damageType) override
        {
            if (Skip(victim))
                return;
            std::lock_guard<std::mutex> lock(mutex);
            Watched* const row = Find(victim);
            if (!row)
                return;
            row->last = {};
            row->last.blow = BlowName(damageType);
            if (row->pendingSpell && damageType == row->pendingType)
            {
                row->last.spellId = row->pendingSpell;
                row->last.spell = row->pendingName;
            }
            row->pendingSpell = 0;
            row->pendingName.clear();
        }

        void OnUnitDeath(Unit* victim, Unit* killer) override
        {
            if (Skip(victim))
                return;
            std::string action;
            if (PlayerbotAI* const botAI = GET_PLAYERBOT_AI(victim->ToPlayer()))
                if (Action* const ran = botAI->LastRan())
                    action = ran->getName();

            std::lock_guard<std::mutex> lock(mutex);
            Watched* const row = Find(victim);
            if (!row)
                return;

            DcDeathWatch::Death death = std::move(row->last);
            row->last = {};
            death.member = victim->GetGUID().GetRawValue();
            death.name = victim->GetName();
            death.mapId = victim->GetMapId();
            death.atMs = getMSTime();
            if (death.blow.empty())
                death.blow = "other";
            if (killer && killer != victim)
            {
                death.killer = killer->GetName();
                if (Creature const* const creature = killer->ToCreature())
                    death.killerEntry = creature->GetEntry();
            }
            death.victimAction = std::move(action);
            deaths.Add(std::move(death));
        }

    private:
        static void NoteSpell(Unit const* target, SpellInfo const* spellInfo, DamageEffectType type)
        {
            if (Skip(target) || !spellInfo)
                return;
            std::lock_guard<std::mutex> lock(mutex);
            if (Watched* const row = Find(target))
            {
                row->pendingSpell = spellInfo->Id;
                row->pendingType = type;
                row->pendingName = spellInfo->SpellName[0] ? spellInfo->SpellName[0] : "";
            }
        }
    };
}

void DcDeathWatch::Watch(std::vector<ObjectGuid> const& members)
{
    std::lock_guard<std::mutex> lock(mutex);
    for (ObjectGuid const guid : members)
        watched[guid] = {};
    watching = !watched.empty();
}

void DcDeathWatch::Forget(std::vector<ObjectGuid> const& members)
{
    std::lock_guard<std::mutex> lock(mutex);
    for (ObjectGuid const guid : members)
    {
        watched.erase(guid);
        deaths.Drop(guid.GetRawValue());
    }
    watching = !watched.empty();
}

std::vector<DcDeathWatch::Death> DcDeathWatch::Take(std::vector<ObjectGuid> const& members, uint32 mapId)
{
    std::vector<uint64> raw;
    raw.reserve(members.size());
    for (ObjectGuid const guid : members)
        raw.push_back(guid.GetRawValue());

    std::lock_guard<std::mutex> lock(mutex);
    return deaths.Take(raw, mapId);
}

void DcDeathWatch::AddScript()
{
    new DungeonClearDeathWatchScript();
}
