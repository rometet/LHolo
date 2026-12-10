// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Build multiplier for the material work list (MAT-02).
//
// A player who builds the same schematic several times needs the requirement
// totals scaled, but the carried inventory must NOT be scaled: it is a real
// observed quantity. This module therefore owns only the arithmetic and the
// admission rules, so the UI, the export and the tests share one definition.
//
// Semantics fixed here (and asserted by tests):
//   * the multiplier is an integer >= 1; 0 and negative values are rejected
//     rather than silently treated as 1, because a rejected edit must not look
//     like a successful one;
//   * scaling saturates at the uint64 maximum instead of wrapping;
//   * "available" (carried) is never scaled;
//   * shortage is recomputed from the scaled requirement, so a multiplier of 3
//     with 100 carried and 128 required yields 384 - 100 = 284, not 3 * 28;
//   * an unknown carried count stays unknown (nullopt), never 0.

#pragma once

#include "structure/MaterialList.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace lholo::structure::material_rules {

// Upper bound accepted from the UI. Large enough for any realistic rebuild
// count, small enough that the scaled totals stay readable in the table.
inline constexpr std::uint64_t kMaxMaterialMultiplier = 9999;

// Returns the multiplier to use, or nullopt when the value is not admissible.
// The caller must keep its previous value on nullopt.
[[nodiscard]] constexpr std::optional<std::uint64_t> normalizeMaterialMultiplier(
    std::uint64_t value
) noexcept {
    if (value < 1 || value > kMaxMaterialMultiplier) return std::nullopt;
    return value;
}

// Parses a decimal multiplier typed by the user. Surrounding spaces are
// ignored; anything else (sign, fraction, hex, empty, overflow) is rejected.
[[nodiscard]] inline std::optional<std::uint64_t> parseMaterialMultiplier(
    std::string_view text
) {
    auto const begin = text.find_first_not_of(" \t");
    if (begin == std::string_view::npos) return std::nullopt;
    auto const end = text.find_last_not_of(" \t");
    text = text.substr(begin, end - begin + 1);
    if (text.empty() || text.size() > 4) return std::nullopt;
    std::uint64_t value{};
    for (char const c : text) {
        if (c < '0' || c > '9') return std::nullopt;
        value = value * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return normalizeMaterialMultiplier(value);
}

// Saturating multiplication; multiplier 0 is treated as 1 so a stale zero can
// never erase a requirement.
[[nodiscard]] constexpr std::uint64_t scaleRequirement(
    std::uint64_t count, std::uint64_t multiplier
) noexcept {
    if (multiplier <= 1) return count;
    if (count > std::numeric_limits<std::uint64_t>::max() / multiplier)
        return std::numeric_limits<std::uint64_t>::max();
    return count * multiplier;
}

// Shortage of one row after scaling. Unknown carried stays unknown.
[[nodiscard]] constexpr std::optional<std::uint64_t> scaledShortage(
    std::uint64_t count,
    std::optional<int> available,
    std::uint64_t multiplier
) noexcept {
    if (!available) return std::nullopt;
    auto const carried = static_cast<std::uint64_t>(*available > 0 ? *available : 0);
    auto const required = scaleRequirement(count, multiplier);
    return required > carried ? required - carried : 0;
}

// A scaled view of a snapshot. The requirements vector is copied because the
// published snapshot is immutable and shared with the render thread; the
// carried counts and ignore set are reused by value.
[[nodiscard]] inline detail::MaterialListSnapshot scaledMaterialSnapshot(
    detail::MaterialListSnapshot const& source,
    std::uint64_t multiplier
) {
    auto result = source;
    if (multiplier <= 1) return result;
    for (auto& row : result.requirements) {
        row.count = scaleRequirement(row.count, multiplier);
    }
    return result;
}

} // namespace lholo::structure::material_rules
