/*
 * mod-dungeon-clear -- wrap-safe comparison of getMSTime() stamps.
 */

#ifndef _PLAYERBOT_DC_CLOCK_H
#define _PLAYERBOT_DC_CLOCK_H

#include <cstdint>

// Whether the clock at `now` has reached the stamp `since`, both getMSTime(), which starts again at 0 after 49.7 days:
// `now >= since` that holds across that step, for stamps less than 24.9 days apart. A stamp a tick ahead of `now` is
// not reached; 0 (no stamp) always is, as with the plain comparison. `now - since` is the time since a reached stamp.
inline constexpr bool DcStampReached(std::uint32_t since, std::uint32_t now)
{
    return since == 0 || static_cast<std::int32_t>(now - since) >= 0;
}

#endif
