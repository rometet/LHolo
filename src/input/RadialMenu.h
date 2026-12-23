#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace lholo::input {
// Persisted clockwise from north. Append new IDs to preserve existing profiles.
enum class RadialAction : int {
    None, Visibility, Materials, Next, Easy, AllLayers, Verification, Previous,
    Fast, Manual, Range, Placed, Files, Count
};
using RadialLayout = std::array<int, 8>;
inline constexpr RadialLayout defaultRadial{1,2,3,4,5,6,7,8};
constexpr bool validAction(int id) {
    return id >= 0 && id < static_cast<int>(RadialAction::Count);
}
inline float radialDeadZone(float width, float height) {
    return std::min(width,height)*.095f;
}
inline int radialSector(float x, float y, float deadZone) {
    if (x*x+y*y <= deadZone*deadZone) return -1;
    constexpr float step = 0.7853981634f;
    return (8 + static_cast<int>(std::floor(std::atan2(x, -y)/step + .5f))) % 8;
}
} // namespace lholo::input
