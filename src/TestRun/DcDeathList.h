/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCDEATHLIST_H
#define _PLAYERBOT_DCDEATHLIST_H

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// The deaths of the watched members that no run has taken yet, in the order they fell. Pure: no core types, no lock
// (DcDeathWatch holds its mutex around every call), so tests/dc-death-list-selftest.cpp builds it alone.
namespace DcDeathWatch
{
    struct Death
    {
        std::uint64_t member = 0;       // the victim's raw guid
        std::string name;
        std::uint32_t mapId = 0;        // where the victim died
        std::uint32_t atMs = 0;         // getMSTime() at the death
        std::string killer;             // "" when nobody dealt the blow (a fall, lava)
        std::uint32_t killerEntry = 0;  // 0 unless a creature
        std::uint32_t spellId = 0;      // 0 for a plain swing, or where the core names no spell
        std::string spell;
        std::string blow;               // "melee" | "spell" | "periodic" | "environment" | "other"
        std::string victimAction;       // the last action the victim's engine executed; "" for no bot
    };

    class DeathList
    {
    public:
        void Add(Death death) { _deaths.push_back(std::move(death)); }

        // Every death of these members since the last call. Those on another map than the run's are dropped: a member
        // who left the instance is no casualty of the run.
        std::vector<Death> Take(std::vector<std::uint64_t> const& members, std::uint32_t mapId)
        {
            std::vector<Death> taken;
            std::erase_if(_deaths, [&](Death& death)
            {
                if (std::find(members.begin(), members.end(), death.member) == members.end())
                    return false;

                if (death.mapId == mapId)
                    taken.push_back(std::move(death));

                return true;
            });
            return taken;
        }

        void Drop(std::uint64_t member)
        {
            std::erase_if(_deaths, [member](Death const& death) { return death.member == member; });
        }

    private:
        std::vector<Death> _deaths;
    };

    // The second of the run a death `ageMs` ago fell in, `totalMs` into the run.
    inline std::uint32_t SecondOfRun(std::uint32_t totalMs, std::uint32_t ageMs)
    {
        return (totalMs - std::min(totalMs, ageMs)) / 1000;
    }
}

#endif  // _PLAYERBOT_DCDEATHLIST_H
