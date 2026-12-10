// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Block patterns and masks for world editing (LH-07 / LH-08 / LH-09).
//
// A "pattern" decides what a cell becomes; a "mask" decides whether a cell is
// touched at all. Keeping both as engine-free value types means the selection
// rules are unit tested without Minecraft, and the native adapter only has to
// resolve a name to a `Block const*`.
//
// Deliberate limits:
//   * a pattern is a weighted list of block states, not a random generator with
//     hidden state, so the same plan always produces the same result;
//   * weights are integers and the total is bounded, so a pattern cannot be
//     built that would overflow the selector;
//   * a mask is a list of exact block states plus an optional "air only" /
//     "non-air only" flag. Substring or prefix matching is NOT supported: a
//     mask that matched "minecraft:stone" would also match
//     "minecraft:stone_bricks", which is a silent wrong-block bug.

#pragma once

#include "worldedit/WorldEditTypes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lholo::worldedit {

// One weighted alternative in a pattern.
struct PatternEntry {
    BlockStateRef  state;
    std::uint32_t  weight{1};
};

inline constexpr std::size_t kMaxPatternEntries = 32;
inline constexpr std::uint32_t kMaxPatternWeight = 10000;

struct BlockPattern {
    std::vector<PatternEntry> entries;

    [[nodiscard]] bool empty() const noexcept { return entries.empty(); }
    [[nodiscard]] std::uint64_t totalWeight() const noexcept {
        std::uint64_t total = 0;
        for (auto const& entry : entries) total += entry.weight;
        return total;
    }
    // Deterministic selection: the same `ordinal` always yields the same entry,
    // so a plan can be replayed and a test can assert an exact result. Returns
    // nullopt for an empty pattern or an all-zero weight set.
    [[nodiscard]] std::optional<BlockStateRef> pick(std::uint64_t ordinal) const {
        auto const total = totalWeight();
        if (total == 0) return std::nullopt;
        auto const target = ordinal % total;
        std::uint64_t cursor = 0;
        for (auto const& entry : entries) {
            if (entry.weight == 0) continue;
            cursor += entry.weight;
            if (target < cursor) return entry.state;
        }
        return entries.back().state;
    }
};

// Admission for a pattern. Returns false with a reason so the caller can show
// why a pattern was rejected instead of silently editing with a fallback.
[[nodiscard]] inline bool validatePattern(BlockPattern const& pattern, std::string& error) {
    if (pattern.entries.empty()) {
        error = "pattern has no entries";
        return false;
    }
    if (pattern.entries.size() > kMaxPatternEntries) {
        error = "pattern has too many entries";
        return false;
    }
    std::uint64_t total = 0;
    for (auto const& entry : pattern.entries) {
        if (entry.state.name.empty()) {
            error = "pattern entry has no block name";
            return false;
        }
        if (entry.weight == 0) {
            error = "pattern entry has zero weight";
            return false;
        }
        if (entry.weight > kMaxPatternWeight) {
            error = "pattern entry weight is too large";
            return false;
        }
        total += entry.weight;
    }
    if (total == 0) {
        error = "pattern has no effective weight";
        return false;
    }
    return true;
}

// What a mask accepts. `Any` touches every cell; the others narrow it.
enum class MaskKind : std::uint8_t {
    Any = 0,
    AirOnly,
    NonAirOnly,
    ExactStates,
};

struct BlockMask {
    MaskKind                  kind{MaskKind::Any};
    std::vector<BlockStateRef> states;

    [[nodiscard]] bool empty() const noexcept { return kind == MaskKind::Any; }

    // True when `current` satisfies the mask. Exact matching compares the block
    // name AND the serialized state payload, so "oak stairs facing north" does
    // not match "oak stairs facing south".
    [[nodiscard]] bool matches(BlockStateRef const& current) const {
        switch (kind) {
        case MaskKind::Any:
            return true;
        case MaskKind::AirOnly:
            return current.name == "minecraft:air" || current.name == "minecraft:cave_air"
                || current.name == "minecraft:void_air";
        case MaskKind::NonAirOnly:
            return !(current.name == "minecraft:air" || current.name == "minecraft:cave_air"
                || current.name == "minecraft:void_air");
        case MaskKind::ExactStates:
            for (auto const& state : states) {
                if (state.name == current.name && state.statePayload == current.statePayload) return true;
            }
            return false;
        }
        return false;
    }
};

// Admission for a mask: an ExactStates mask with no states would match nothing,
// which is almost certainly a mistake rather than an intentional no-op.
[[nodiscard]] inline bool validateMask(BlockMask const& mask, std::string& error) {
    if (mask.kind == MaskKind::ExactStates && mask.states.empty()) {
        error = "exact-state mask has no states";
        return false;
    }
    for (auto const& state : mask.states) {
        if (state.name.empty()) {
            error = "mask state has no block name";
            return false;
        }
    }
    return true;
}

} // namespace lholo::worldedit
