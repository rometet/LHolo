#pragma once
class Player;
namespace lholo::place::detail::native_inventory_swap {
// Pure admission contract, shared by production and offline policy checks.
[[nodiscard]] constexpr bool eligible(bool localPlayer,bool supportedMode,bool senderReady,bool gameThread) noexcept {
    return localPlayer && supportedMode && senderReady && gameThread;
}
[[nodiscard]] bool nativeSwapEnabled(Player& player);
inline thread_local bool capturing{};
inline thread_local unsigned normalSends{};
inline thread_local bool placedSameTick{};
inline thread_local bool awaitingPlace{};
// Only a genuine ambiguous exchange (a written slot whose native result was
// not verified, or an exception after the slots were touched) stops further
// placement. Set once, at the mutation boundary, and never cleared by a guess.
inline bool failed{};
// Read-only burst observation: which stack an accepted native write used.
inline thread_local int tNativeArrivalSlot{-1};
inline thread_local int tNativeArrivalCount{};
inline thread_local int tNativePlaceCount{};
} // namespace lholo::place::detail::native_inventory_swap
