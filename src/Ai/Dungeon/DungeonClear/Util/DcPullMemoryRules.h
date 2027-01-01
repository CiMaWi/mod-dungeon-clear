/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCPULLMEMORYRULES_H
#define _PLAYERBOT_DCPULLMEMORYRULES_H

#include <algorithm>
#include <cstdint>
#include <vector>

// A FAILED PULL IS REMEMBERED BY ITS PACK (dungeons-5 DN12). Only the one target was remembered, so the pack's other
// member became the target, failed too and overwrote the first: two members took turns, 220 failures in one log. Now
// every creature of the pack is kept on the run's record, one entry per pack, and such a pack is walked up to and
// fought where it stands. It is forgotten once it was in a fight and no member is any longer (it reset, the party
// lost), or once no member is alive.
//
// Game-free: pinned by tests/dc-pull-memory-rules-selftest.cpp.
namespace DcPullMemoryRules
{
    struct Pack
    {
        std::vector<uint64_t> members;
        bool fought = false;  // a member was seen in a fight since the pull failed
    };

    // A member as the glue reads it; a creature that is gone reads as dead
    struct Seen
    {
        bool alive = false;
        bool inFight = false;
    };

    inline bool Has(std::vector<Pack> const& packs, uint64_t guid)
    {
        for (Pack const& pack : packs)
            if (std::find(pack.members.begin(), pack.members.end(), guid) != pack.members.end())
                return true;
        return false;
    }

    // `members`: the failed target and its pack. A pull its boss row forces again (`forced`) is not given up on. A
    // member already remembered takes its whole entry into the new one
    inline void Remember(std::vector<Pack>& packs, std::vector<uint64_t> const& members, bool forced = false)
    {
        if (forced || members.empty())
            return;
        Pack merged;
        merged.members = members;
        for (auto it = packs.begin(); it != packs.end();)
        {
            bool const shares = std::any_of(members.begin(), members.end(), [&it](uint64_t const guid)
                { return std::find(it->members.begin(), it->members.end(), guid) != it->members.end(); });
            if (!shares)
            {
                ++it;
                continue;
            }
            for (uint64_t const guid : it->members)
                if (std::find(merged.members.begin(), merged.members.end(), guid) == merged.members.end())
                    merged.members.push_back(guid);
            merged.fought = merged.fought || it->fought;
            it = packs.erase(it);
        }
        packs.push_back(std::move(merged));
    }

    // `read`: uint64_t guid -> Seen
    template <class Read>
    inline void Forget(std::vector<Pack>& packs, Read const& read)
    {
        for (auto it = packs.begin(); it != packs.end();)
        {
            bool alive = false;
            bool inFight = false;
            for (uint64_t const guid : it->members)
            {
                Seen const seen = read(guid);
                alive = alive || seen.alive;
                inFight = inFight || (seen.alive && seen.inFight);
            }
            it->fought = it->fought || inFight;
            if (!alive || (it->fought && !inFight))
                it = packs.erase(it);
            else
                ++it;
        }
    }
}

#endif  // _PLAYERBOT_DCPULLMEMORYRULES_H
