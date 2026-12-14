#pragma once
#include <array>
#include <cstddef>
#include <limits>
#include <string_view>
#include <string>

namespace lholo::structure {
// Exact material identity: normal (aux=0) items preserve the historical key.
inline std::string materialInventoryKey(std::string_view id,int aux) {
    if(id.empty())return {};
    auto key=std::string{id};
    if(aux!=0)key+="|aux="+std::to_string(aux);
    return key;
}
// Bound on nested container slots visited for one 36-slot inventory read.
// 36 full shulker boxes alone are 36 * 27 = 972 slots. Ordinary bundles add up
// to 64 slots each; 4096 leaves room for all 36 shulkers plus 36 full bundles
// (972 + 2304 = 3276) and a small safety margin. Any larger/crafted nesting is
// reported as an incomplete read instead of doing unbounded game-tick work.
inline constexpr int kInventoryNestedSlotBudget = 4096;
// Shulker box -> contents -> nested storage item -> ... Four levels covers the
// legitimate vanilla nesting the UI can expose; deeper data fails closed.
inline constexpr int kInventoryNestingDepthLimit = 4;

inline constexpr bool inventoryDepthAllowsExpansion(int depth) noexcept {
    return depth >= 0 && depth < kInventoryNestingDepthLimit;
}

inline bool isShulkerInventoryContainer(std::string_view name) noexcept {
    if (name.starts_with("minecraft:")) name.remove_prefix(10);
    return name == "shulker_box" || (name.size() > 12 && name.ends_with("_shulker_box"));
}

using ShulkerInventorySlotState = std::array<bool, 27>;

template <std::size_t N>
inline bool claimInventorySlot(
    std::array<bool, N>& slots, int slot, int count
) noexcept {
    if (slot < 0 || slot >= static_cast<int>(N) || count <= 0 || count > 127
        || slots[static_cast<std::size_t>(slot)]) {
        return false;
    }
    slots[static_cast<std::size_t>(slot)] = true;
    return true;
}

inline bool claimShulkerInventorySlot(
    ShulkerInventorySlotState& slots, int slot, int count
) noexcept {
    return claimInventorySlot(slots, slot, count);
}

// Count visited nested slots across all 36 carried stacks, including nested
// containers, so malicious storage data cannot trigger unbounded game-tick work.
inline bool claimNestedInventorySlots(int& remaining, std::size_t size, std::size_t limit) noexcept {
    if (remaining < 0 || size > limit || size > static_cast<std::size_t>(remaining)) return false;
    remaining -= static_cast<int>(size);
    return true;
}

inline int inventoryCountAfterStack(int count, int amount) noexcept {
    if (count < 0) count = 0;
    if (amount <= 0) return count;
    auto const cap = (std::numeric_limits<int>::max)();
    return amount > cap - count ? cap : count + amount;
}
} // namespace lholo::structure
