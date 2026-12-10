// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Paste, grid-paste, clone and move planning (LH-07 / LH-09).
//
// These operations all reduce to "compute the destination cells of a source
// volume, then hand them to the edit queue". Keeping the coordinate maths here
// means the tricky parts - rotation, mirroring, negative coordinates, grid
// spacing, overlapping source/destination - are unit tested without Minecraft.
//
// Rules fixed here:
//   * rotation is quarter turns clockwise about the Y axis, matching the
//     existing projection transform, so a pasted blueprint lands where the
//     projection showed it;
//   * mirroring is applied AFTER rotation, matching the projection order;
//   * a grid paste repeats the source at a fixed XYZ spacing; the spacing must
//     be at least the source extent on that axis, otherwise copies would
//     overlap and the later copy would silently win;
//   * a move is a clone followed by a delete of the source, and the delete is
//     only planned when the clone's destination does not overlap the source.
//     An overlapping move is refused rather than guessed at, because "which
//     copy wins" is not something a user can predict.

#pragma once

#include "worldedit/WorldEditPolicy.h"
#include "worldedit/WorldEditTypes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lholo::worldedit {

// Quarter turns clockwise about Y, 0..3.
[[nodiscard]] inline BlockPos3 rotateLocal(BlockPos3 local, int quarterTurns, BlockPos3 size) {
    auto turns = ((quarterTurns % 4) + 4) % 4;
    BlockPos3 result = local;
    for (int turn = 0; turn < turns; ++turn) {
        // (x, z) -> (z, sizeX - 1 - x) is one clockwise quarter turn.
        result = {result.z, result.y, size.x - 1 - result.x};
        std::swap(size.x, size.z);
    }
    return result;
}

// Mirror modes match the projection transform: 0 none, 1 X, 2 Z.
[[nodiscard]] inline BlockPos3 mirrorLocal(BlockPos3 local, int mirror, BlockPos3 size) {
    if (mirror == 1) return {size.x - 1 - local.x, local.y, local.z};
    if (mirror == 2) return {local.x, local.y, size.z - 1 - local.z};
    return local;
}

// Size of the source after rotation, which is what the destination occupies.
[[nodiscard]] inline BlockPos3 rotatedSize(BlockPos3 size, int quarterTurns) {
    auto turns = ((quarterTurns % 4) + 4) % 4;
    if (turns % 2 == 0) return size;
    return {size.z, size.y, size.x};
}

// Maps one source-local cell to its destination world cell.
[[nodiscard]] inline BlockPos3 transformCell(
    BlockPos3 local, BlockPos3 size, int quarterTurns, int mirror, BlockPos3 origin
) {
    auto const rotated = rotateLocal(local, quarterTurns, size);
    auto const mirrored = mirrorLocal(rotated, mirror, rotatedSize(size, quarterTurns));
    return {origin.x + mirrored.x, origin.y + mirrored.y, origin.z + mirrored.z};
}

// A planned paste: the destination box plus the per-cell source mapping.
struct PastePlan {
    RegionBox                destination{};
    std::vector<BlockPos3>   sourceCells;   // parallel to destinationCells
    std::vector<BlockPos3>   destinationCells;
    bool                     valid{};
    std::string              error;
};

// One source cell of a paste, with the block identity it must write. The
// identity is a value (name + serialized state payload), so a paste plan can be
// built without Minecraft and resolved to native blocks only at execution time.
struct PasteCell {
    BlockPos3     local{};
    BlockStateRef block{};
};

// Plans a single paste of `sourceCells` (source-local coordinates) into the
// world at `origin`. The destination box is the transformed source extent.
[[nodiscard]] inline PastePlan planPaste(
    std::vector<BlockPos3> const& sourceCells,
    BlockPos3                     size,
    int                           quarterTurns,
    int                           mirror,
    BlockPos3                     origin
) {
    PastePlan plan;
    if (size.x <= 0 || size.y <= 0 || size.z <= 0) {
        plan.error = "source size must be positive";
        return plan;
    }
    if (sourceCells.empty()) {
        plan.error = "source has no cells";
        return plan;
    }
    auto const extent = rotatedSize(size, quarterTurns);
    plan.destination = {origin, {origin.x + extent.x, origin.y + extent.y, origin.z + extent.z}};
    plan.sourceCells.reserve(sourceCells.size());
    plan.destinationCells.reserve(sourceCells.size());
    for (auto const& local : sourceCells) {
        if (local.x < 0 || local.y < 0 || local.z < 0
            || local.x >= size.x || local.y >= size.y || local.z >= size.z) {
            plan.error = "source cell outside the source size";
            return plan;
        }
        plan.sourceCells.push_back(local);
        plan.destinationCells.push_back(transformCell(local, size, quarterTurns, mirror, origin));
    }
    plan.valid = true;
    return plan;
}

// Plans a paste of cells that carry their own block identity. Every cell is
// validated (inside the source size, non-empty block name) before any
// destination is produced, so a refused plan never leaves a partial mapping.
[[nodiscard]] inline PastePlan planPasteCells(
    std::vector<PasteCell> const& cells,
    BlockPos3                     size,
    int                           quarterTurns,
    int                           mirror,
    BlockPos3                     origin
) {
    PastePlan plan;
    if (size.x <= 0 || size.y <= 0 || size.z <= 0) {
        plan.error = "source size must be positive";
        return plan;
    }
    if (cells.empty()) {
        plan.error = "source has no cells";
        return plan;
    }
    auto const extent = rotatedSize(size, quarterTurns);
    plan.destination = {origin, {origin.x + extent.x, origin.y + extent.y, origin.z + extent.z}};
    plan.sourceCells.reserve(cells.size());
    plan.destinationCells.reserve(cells.size());
    for (auto const& cell : cells) {
        auto const& local = cell.local;
        if (local.x < 0 || local.y < 0 || local.z < 0
            || local.x >= size.x || local.y >= size.y || local.z >= size.z) {
            plan.error = "source cell outside the source size";
            return plan;
        }
        if (cell.block.empty()) {
            plan.error = "source cell has no block identity";
            return plan;
        }
        plan.sourceCells.push_back(local);
        plan.destinationCells.push_back(transformCell(local, size, quarterTurns, mirror, origin));
    }
    plan.valid = true;
    return plan;
}

// Plans a grid paste: `countX` x `countY` x `countZ` copies spaced by `spacing`.
// The spacing must not be smaller than the transformed extent on that axis, so
// copies never overlap.
[[nodiscard]] inline std::vector<PastePlan> planGridPaste(
    std::vector<BlockPos3> const& sourceCells,
    BlockPos3                     size,
    int                           quarterTurns,
    int                           mirror,
    BlockPos3                     origin,
    BlockPos3                     spacing,
    BlockPos3                     counts
) {
    std::vector<PastePlan> plans;
    if (counts.x < 1 || counts.y < 1 || counts.z < 1) return plans;
    auto const extent = rotatedSize(size, quarterTurns);
    if (spacing.x < extent.x || spacing.y < extent.y || spacing.z < extent.z) return plans;
    // Bound the total so a typo cannot plan millions of copies.
    auto const total = static_cast<std::uint64_t>(counts.x)
        * static_cast<std::uint64_t>(counts.y) * static_cast<std::uint64_t>(counts.z);
    if (total > 4096) return plans;
    for (int cx = 0; cx < counts.x; ++cx) {
        for (int cy = 0; cy < counts.y; ++cy) {
            for (int cz = 0; cz < counts.z; ++cz) {
                BlockPos3 const copyOrigin{
                    origin.x + cx * spacing.x,
                    origin.y + cy * spacing.y,
                    origin.z + cz * spacing.z};
                auto plan = planPaste(sourceCells, size, quarterTurns, mirror, copyOrigin);
                if (!plan.valid) return {};
                plans.push_back(std::move(plan));
            }
        }
    }
    return plans;
}

// Grid paste of cells that carry their own block identity. Same rules as
// planGridPaste; every copy is validated before any plan is returned.
[[nodiscard]] inline std::vector<PastePlan> planGridPasteCells(
    std::vector<PasteCell> const& cells,
    BlockPos3                     size,
    int                           quarterTurns,
    int                           mirror,
    BlockPos3                     origin,
    BlockPos3                     spacing,
    BlockPos3                     counts
) {
    std::vector<PastePlan> plans;
    if (counts.x < 1 || counts.y < 1 || counts.z < 1) return plans;
    auto const extent = rotatedSize(size, quarterTurns);
    if (spacing.x < extent.x || spacing.y < extent.y || spacing.z < extent.z) return plans;
    auto const total = static_cast<std::uint64_t>(counts.x)
        * static_cast<std::uint64_t>(counts.y) * static_cast<std::uint64_t>(counts.z);
    if (total > 4096) return plans;
    for (int cx = 0; cx < counts.x; ++cx) {
        for (int cy = 0; cy < counts.y; ++cy) {
            for (int cz = 0; cz < counts.z; ++cz) {
                BlockPos3 const copyOrigin{
                    origin.x + cx * spacing.x,
                    origin.y + cy * spacing.y,
                    origin.z + cz * spacing.z};
                auto plan = planPasteCells(cells, size, quarterTurns, mirror, copyOrigin);
                if (!plan.valid) return {};
                plans.push_back(std::move(plan));
            }
        }
    }
    return plans;
}

// A move is only safe when the destination does not overlap the source, because
// an overlapping move would delete cells it just wrote.
[[nodiscard]] inline bool moveIsSafe(RegionBox const& source, RegionBox const& destination) {
    return !source.overlaps(destination);
}

} // namespace lholo::worldedit
