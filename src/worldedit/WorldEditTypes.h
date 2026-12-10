// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// World-edit value types (LH-06 .. LH-09, engine-free layer).
//
// These are plain values so the whole world-edit engine can be planned,
// bounded and unit tested without Minecraft. The native adapter converts them
// to/from `BlockPos` and `Block const*` at the single boundary where the game
// is actually touched.
//
// Coordinate convention, fixed here and asserted by tests:
//   * a `RegionBox` is inclusive on `min` and EXCLUSIVE on `max`, matching the
//     projection edit model and the existing capture bounds;
//   * a box is valid only when every axis has a positive extent, so an empty
//     box is refused instead of silently doing nothing;
//   * world coordinates are signed and may be negative; nothing in this layer
//     assumes a non-negative origin.

#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace lholo::worldedit {

struct BlockPos3 {
    int x{}, y{}, z{};
    auto operator<=>(BlockPos3 const&) const = default;
};

// Inclusive-min / exclusive-max box.
struct RegionBox {
    BlockPos3 min{};
    BlockPos3 max{};

    [[nodiscard]] bool valid() const noexcept {
        return max.x > min.x && max.y > min.y && max.z > min.z;
    }
    [[nodiscard]] std::uint64_t volume() const noexcept {
        if (!valid()) return 0;
        return static_cast<std::uint64_t>(max.x - min.x)
            * static_cast<std::uint64_t>(max.y - min.y)
            * static_cast<std::uint64_t>(max.z - min.z);
    }
    [[nodiscard]] bool contains(BlockPos3 pos) const noexcept {
        return pos.x >= min.x && pos.x < max.x
            && pos.y >= min.y && pos.y < max.y
            && pos.z >= min.z && pos.z < max.z;
    }
    [[nodiscard]] bool overlaps(RegionBox const& other) const noexcept {
        return min.x < other.max.x && other.min.x < max.x
            && min.y < other.max.y && other.min.y < max.y
            && min.z < other.max.z && other.min.z < max.z;
    }
    bool operator==(RegionBox const&) const = default;
};

// A block identity as the engine-free layer sees it: the namespaced type name
// plus the serialized state payload. `statePayload` is the same compound
// payload the .mcstructure writer consumes, so a captured state can be written
// to a file and replayed without a second representation.
struct BlockStateRef {
    std::string name;
    std::string statePayload;

    [[nodiscard]] bool empty() const noexcept { return name.empty(); }
    bool operator==(BlockStateRef const&) const = default;
};

// One cell of a planned operation. `before` is filled in by the executor when
// it reads the world, so the journal can restore the exact previous state.
struct CellChange {
    BlockPos3     pos{};
    BlockStateRef after;
    BlockStateRef before;
    bool          hadBlockEntity{};
    std::string   blockEntityPayload;
};

} // namespace lholo::worldedit
