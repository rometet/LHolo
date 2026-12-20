#pragma once
#include <atomic>

namespace lholo::place::fast {
inline std::atomic_int protectedSlots{};
inline bool locked(int slot) noexcept {
    return slot>=0 && slot<9 && (protectedSlots.load(std::memory_order_relaxed)&(1<<slot));
}
}
