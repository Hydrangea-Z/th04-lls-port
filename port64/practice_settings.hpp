#pragma once

#include <cstdint>

namespace th04::portable::practice {

inline constexpr std::uint32_t max_starting_score=999999990u;

// All stock values are internal values (lives includes the current ship).
// Score is the visible score, in multiples of ten, not the internal award unit.
struct Settings {
    std::uint32_t lives=3,bombs=2,power=1,dream=0,performance=16;
    bool rank_lock=false;
    std::uint32_t score=0;
    std::uint32_t continues=0,extends=0,misses=0,bombs_used=0,point_items=0,graze=0,power_overflow=0;
    bool timedown=false,fixed_seed=false;
    std::uint32_t seed=0;
};

} // namespace th04::portable::practice
