#pragma once
class Player;
namespace lholo::place::detail::zero_swap_qa {
#ifdef LHOLO_NATIVE_PLACEMENT_QA
// Opt-in QA boundary: true only for a real local player in Survival/Creative
// in a disposable world where the zero-tick-swap QA flag exists.
bool zeroSwapExperimentEnabled(Player& player);
#endif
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
} // namespace lholo::place::detail::zero_swap_qa
