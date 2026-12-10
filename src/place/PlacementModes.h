// Value snapshot shared by the placement owner and the menu control plane.
#pragma once

#include <cstdint>

namespace lholo::place {

// The assisted-placement routes are mutually exclusive. The numeric values are
// persisted in config.json, so existing values must never change.
//
// Easy is the ordinary, conservative route: one crosshair target and one legal
// placement per tick/action. EasyMulti is a separate, explicit opt-in route for
// the formerly always-on protected burst/floor/column behaviour. It is never
// selected automatically from old settings, and it still uses the same reach,
// native prediction, material, queue and authorization checks.
enum class PlacementMode : std::uint8_t {
    Off       = 0,
    Easy      = 1,
    Range     = 2,
    Manual    = 3,
    EasyMulti = 4,
};

[[nodiscard]] constexpr bool isValidPlacementMode(int value) noexcept {
    return value >= static_cast<int>(PlacementMode::Off)
        && value <= static_cast<int>(PlacementMode::EasyMulti);
}

// True for both Easy variants. Existing code that only distinguishes assisted
// easy placement from manual/range keeps working; callers that must know
// whether multi-placement is allowed use `multi` (or placementMode()).
[[nodiscard]] constexpr bool isEasyPlacementMode(PlacementMode mode) noexcept {
    return mode == PlacementMode::Easy || mode == PlacementMode::EasyMulti;
}

struct PlacementModes {
    bool enabled{}; // Easy or EasyMulti
    bool manual{};
    bool range{};
    bool multi{}; // EasyMulti specifically
    std::uint64_t revision{};
};

// Maps a snapshot to its single effective mode. Manual wins over everything;
// EasyMulti wins over ordinary Easy, which wins over Range. The menu and the
// hotkey path always keep the flags exclusive, so this order only matters for a
// defensive malformed snapshot.
[[nodiscard]] constexpr PlacementMode modeFromFlags(
    bool easy, bool range, bool manual, bool multi = false
) noexcept {
    if (manual) return PlacementMode::Manual;
    if (multi) return PlacementMode::EasyMulti;
    if (easy) return PlacementMode::Easy;
    if (range) return PlacementMode::Range;
    return PlacementMode::Off;
}

} // namespace lholo::place
