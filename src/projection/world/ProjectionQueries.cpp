// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "projection/world/ProjectionQueries.h"
#include "block/BlockPlacementRules.h"

#include "projection/core/ProjectionInternalTypes.h"
#include "projection/core/ProjectionState.h"
#include "projection/core/ProjectionCoordinateBounds.h"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/level/material/Material.h"

namespace lholo::projection::detail {

ProjectionQuery queryProjectionCell(
    ProjectionState const& state,
    BlockPos const&        worldPosition
) {
    if (!state.worldLookup) {
        return {nullptr, false};
    }
    auto const key = std::tuple{worldPosition.x, worldPosition.y, worldPosition.z};
    auto const foundIndex = state.worldLookup->indexAt(key);
    if (!foundIndex || *foundIndex >= state.correctionStates.size()) {
        return {nullptr, false};
    }
    Block const* block = state.worldLookup->blockAt(key);
    // Liquids have no normal block item, so they are never a valid place target.
    if (block && block->getBlockType().mMaterial.get().mLiquid) block = nullptr;
    bool const missing = state.correctionStates.get(*foundIndex) == CorrectionState::Missing;
    return {block, missing};
}

std::vector<RangeCandidate> queryMissingProjectionCells(
    ProjectionState const& state,
    Vec3 const&            center,
    float                  radius
) {
    std::vector<RangeCandidate> result;
    auto const bounds = projectionRangeBox({center.x, center.y, center.z}, radius);
    if (!state.worldLookup || !bounds) {
        return result;
    }
    // Only visit cells in the axis-aligned box around the center: with a small
    // radius this is far cheaper than walking the whole virtual-world map.
    double const r2 = static_cast<double>(radius) * radius;
    // The loop counters can advance past INT_MAX without signed overflow;
    // every actual cell remains within the checked int-coordinate bounds.
    for (auto y = bounds->min[1]; y <= bounds->max[1]; ++y) {
        for (auto z = bounds->min[2]; z <= bounds->max[2]; ++z) {
            for (auto x = bounds->min[0]; x <= bounds->max[0]; ++x) {
                auto const key = std::tuple{static_cast<int>(x), static_cast<int>(y), static_cast<int>(z)};
                auto const foundIndex = state.worldLookup->indexAt(key);
                if (!foundIndex || *foundIndex >= state.correctionStates.size()) {
                    continue;
                }
                auto const correction = state.correctionStates.get(*foundIndex);
                if (correction != CorrectionState::Missing && correction != CorrectionState::WrongType) continue;
                double const dx = static_cast<double>(x) + 0.5 - center.x;
                double const dy = static_cast<double>(y) + 0.5 - center.y;
                double const dz = static_cast<double>(z) + 0.5 - center.z;
                if (dx * dx + dy * dy + dz * dz > r2) continue;
                Block const* block = state.worldLookup->blockAt(key);
                // The first half is a different block type. The placement planner
                // verifies the live slab pair and exposed face before merging.
                if (correction == CorrectionState::WrongType
                    && (!block || !lholo::block::isVanillaDoubleSlab(block->getTypeName()))) continue;
                // Liquids have no normal block item, so they are never a valid place target.
                if (block && block->getBlockType().mMaterial.get().mLiquid) block = nullptr;
                if (!block) continue;
                result.push_back({static_cast<int>(x), static_cast<int>(y), static_cast<int>(z), block});
            }
        }
    }
    std::sort(result.begin(), result.end(), [&center](RangeCandidate const& a, RangeCandidate const& b) {
        auto const distSq = [&center](RangeCandidate const& candidate) {
            double const dx = static_cast<double>(candidate.x) + 0.5 - center.x;
            double const dy = static_cast<double>(candidate.y) + 0.5 - center.y;
            double const dz = static_cast<double>(candidate.z) + 0.5 - center.z;
            return dx * dx + dy * dy + dz * dz;
        };
        auto const da = distSq(a), db = distSq(b);
        return da != db ? da < db : std::tuple{a.x, a.y, a.z} < std::tuple{b.x, b.y, b.z};
    });
    return result;
}

} // namespace lholo::projection::detail
