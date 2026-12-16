/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCTORCHLOOTERRULES_H
#define _PLAYERBOT_DCTORCHLOOTERRULES_H

#include <vector>

// Who takes a keeper's torch from its corpse (Blackrock Depths' Lyceum, dungeons WD32-ii), game-free so a selftest
// proves it (tests/dc-torch-looter-rules-selftest.cpp).
//
// The fault it closes: the loot was tried by whoever stood at the corpse; with full bags the core refused it
// (EQUIP_ERR_INVENTORY_FULL), the corpse kept its torch and the next tick tried the same member again, without end
// (28870 attempts in two minutes in WD32-ii's run 2, three in a real clear of run 1). A player with full bags lets
// someone else take it. So only a member with room for the torch (the core's own store check) is ever chosen:
// - Loot: a member with room stands at the corpse (the leader first);
// - Walk: between fights, the nearest member with room walks to the corpse;
// - Wait: in a fight, nobody with room is at the corpse (nobody is walked; the fight owns movement);
// - NoRoom: no living member has room. The step ends (a stall with its reason): no retry, no item granted.
namespace DcTorchLooterRules
{
struct Member
{
    bool atCorpse = false;
    bool hasRoom = false;
    bool isLeader = false;
    float distance = 0.0f;
};

enum class Act
{
    Loot,
    Walk,
    Wait,
    NoRoom,
};

struct Choice
{
    Act act = Act::NoRoom;
    int member = -1;
};

inline Choice Choose(std::vector<Member> const& members, bool walkAllowed)
{
    int looter = -1;
    int walker = -1;
    for (int i = 0; i < static_cast<int>(members.size()); ++i)
    {
        Member const& m = members[i];
        if (!m.hasRoom)
            continue;
        if (m.atCorpse && (looter < 0 || (m.isLeader && !members[looter].isLeader)))
            looter = i;
        if (walker < 0 || m.distance < members[walker].distance)
            walker = i;
    }
    if (looter >= 0)
        return {Act::Loot, looter};
    if (walker < 0)
        return {Act::NoRoom, -1};
    if (!walkAllowed)
        return {Act::Wait, -1};
    return {Act::Walk, walker};
}
}  // namespace DcTorchLooterRules

#endif  // _PLAYERBOT_DCTORCHLOOTERRULES_H
