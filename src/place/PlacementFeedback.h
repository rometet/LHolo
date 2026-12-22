#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

namespace lholo::place::fast {
using U64 = std::uint64_t;
enum class Stop { Hit, Support, Projection, Family, Visited, Material, Inventory, Prediction,
                  Owner, Equipment, Uncertain, Correction, Busy, Interaction, Budget, Locked, Count };
inline constexpr std::array reasons{"hit","support","projection","family","visited","material",
    "inventory","prediction","owner","equipment","uncertain","correction","busy","interaction","tick limit","protected slots"};
static_assert(reasons.size()==static_cast<unsigned>(Stop::Count));
inline std::atomic<Stop> lastStop{Stop::Hit};
inline std::atomic_bool restoreHand{}, failureHud{true}, autoLayer{};
// Publish the reason and expiry together: the HUD never reads game objects.
inline std::atomic<U64> failure{};
inline void report(Stop stop,U64 now,bool placed) noexcept {
    if (placed) failure=0;
    if (!failureHud || stop==Stop::Hit || stop==Stop::Projection || stop==Stop::Visited
        || stop==Stop::Busy || stop==Stop::Owner || stop==Stop::Budget || stop==Stop::Interaction) return;
    failure=((now+1600)<<8)|static_cast<unsigned>(stop);
}
inline std::optional<Stop> failureAt(U64 now) noexcept {
    auto const value=failure.load();
    if (!failureHud || now>=value>>8) return {};
    return static_cast<Stop>(value&255);
}

// Easy evaluates on hover every tick. Only surface a persistent failure on
// the same projection, and retire it independently of the fast mode HUD.
inline std::atomic<U64> easyFailure{};
inline void reportEasy(Stop stop, U64 now, U64 aimedSince) noexcept {
    if (failureHud && now >= aimedSince && now - aimedSince >= 150)
        easyFailure = ((now + 350) << 8) | static_cast<unsigned>(stop);
}
inline std::optional<Stop> easyFailureAt(U64 now) noexcept {
    auto const value = easyFailure.load();
    if (!failureHud || now >= (value >> 8)) return {};
    return static_cast<Stop>(value & 255);
}
} // namespace lholo::place::fast
