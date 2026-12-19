#pragma once

namespace lholo::place {
enum class PlacementRoute { Easy, Manual, Range, ProPlace, RotationDelivery, NativeInventorySwap };
enum class PlacementStopReason {
    None, TickHook, ManualHooks, UseHook, RotationHook, FastObserverHooks, NativeSwap
};
struct PlacementHookState {
    bool tick{},manualStart{},manualUseItem{},manualStop{},manualBuild{};
    bool trapdoorUse{},rotation{},continuation{},update{},action{};
};
[[nodiscard]] constexpr PlacementStopReason placementStopReason(
    PlacementRoute route,PlacementHookState const& h,bool nativeSwap=true
) noexcept {
    if(!h.tick)return PlacementStopReason::TickHook;
    switch(route) {
    case PlacementRoute::Manual:
        return h.manualStart&&h.manualUseItem&&h.manualStop&&h.manualBuild
            ? PlacementStopReason::None : PlacementStopReason::ManualHooks;
    case PlacementRoute::RotationDelivery:
        return h.rotation ? PlacementStopReason::None : PlacementStopReason::RotationHook;
    case PlacementRoute::NativeInventorySwap:
        return nativeSwap ? PlacementStopReason::None : PlacementStopReason::NativeSwap;
    case PlacementRoute::Easy:
    case PlacementRoute::Range:
        return h.trapdoorUse ? PlacementStopReason::None : PlacementStopReason::UseHook;
    case PlacementRoute::ProPlace:
        if(!h.trapdoorUse)return PlacementStopReason::UseHook;
        if(!h.rotation)return PlacementStopReason::RotationHook;
        return h.continuation&&(h.update||h.action)
            ? PlacementStopReason::None : PlacementStopReason::FastObserverHooks;
    }
    return PlacementStopReason::TickHook;
}
} // namespace lholo::place
