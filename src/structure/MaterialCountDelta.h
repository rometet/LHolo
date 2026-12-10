#pragma once
#include "structure/MaterialTypePresence.h"
#include <cstdint>
#include <limits>
#include <type_traits>

namespace lholo::structure {

// Apply one cell's body/liquid material-presence delta to an aggregated count
// map. Returns false only when a decrement cannot be satisfied, which means the
// caller's baseline and the projection mask disagree; callers must then fail
// closed instead of publishing a partial count.
template <class Counts, class Key>
inline bool adjustMaterialCount(Counts& counts, Key blockValue, bool add) {
    if constexpr (std::is_pointer_v<Key>) {
        if (!blockValue) return true;
    }
    using Value = typename Counts::mapped_type;
    if (add) {
        auto& count = counts[blockValue];
        auto const cap = (std::numeric_limits<Value>::max)();
        if (count == cap) return true;
        count = static_cast<Value>(count + 1);
        return true;
    }
    auto found = counts.find(blockValue);
    if (found == counts.end() || found->second <= 0) return false;
    if (found->second <= 1) counts.erase(found);
    else --found->second;
    return true;
}

// Shared by the production HUD delta path and its regression tests.
template <class BodyCounts, class LiquidCounts, class BodyKey, class LiquidKey>
inline bool applyMaterialPresenceChange(
    BodyCounts& body, LiquidCounts& liquid,
    BodyKey bodyKey, LiquidKey liquidKey, std::uint8_t before, std::uint8_t after
) {
    auto const bodyDelta = materialNeededDelta(before, after, false);
    if (bodyDelta != 0 && !adjustMaterialCount(body, bodyKey, bodyDelta > 0)) return false;
    auto const liquidDelta = materialNeededDelta(before, after, true);
    if (liquidDelta != 0 && !adjustMaterialCount(liquid, liquidKey, liquidDelta > 0)) return false;
    return true;
}
} // namespace lholo::structure
