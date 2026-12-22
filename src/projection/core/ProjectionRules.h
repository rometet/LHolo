// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Pure projection rules. Functions in this module do not read projection
// runtime state and do not own Minecraft or rendering resources.

#pragma once

#include "structure/PlacementTransform.h"

#include "structure/LayerDisplayTypes.h"
#include "projection/runtime/WorldEventInterest.h"

#include <cstdint>
#include <string_view>

#include "projection/core/ProjectionInternalTypes.h"
#include "projection/core/ProjectionWorldBounds.h"
#include <optional>
#include "structure/StructureLoader.h"

#include "mc/util/Mirror.h"
#include "mc/util/Rotation.h"
#include "mc/world/level/block/BlockRenderLayer.h"

class Block;
class BlockSource;
class IConstBlockSource;
class LegacyStructureSettings;

namespace lholo::projection::detail {

inline int projectionLayer(structure::LoadedStructure const& loaded, BlockPos const& local,
    structure::LayerAxis axis, int mirror, int rotation) {
    return structure::layerOf({{loaded.sizeX,loaded.sizeY,loaded.sizeZ},{},rotation,mirror},
        {local.x,local.y,local.z},axis);
}
inline int projectionLayer(structure::LoadedStructure const& loaded, structure::LoadedStructure::RenderBlock const& entry,
    structure::LayerAxis axis, int mirror, int rotation) {
    return projectionLayer(loaded,BlockPos{entry.x,entry.y,entry.z},axis,mirror,rotation);
}
WorldEventInterest makeProjectionWorldEventInterest(
    structure::LoadedStructure const& loaded, std::array<int, 3> const& origin,
    int mirrorMode, int rotation
);

RenderBucket renderBucketFor(BlockRenderLayer layer);

inline constexpr std::uint32_t SpruceLeafTintAbgr = 0x00619961U;
std::uint32_t applySpruceLeafTintAbgr(std::uint32_t color);

// A zero fallback keeps regular modulation for non-leaf foliage.
std::uint32_t applyFoliageTintAbgr(std::uint32_t color, std::uint32_t tint, std::uint32_t leafFallback);

// Praxis visual contract for packed AABBGGRR terrain colors. Minecraft's
// native RGB/AO and native alpha are multiplied once after tessellation;
// opacity never replaces the source alpha.
std::uint32_t applyGhostAppearanceAbgr(
    std::uint32_t nativeColor,
    float         opacity,
    float         blueTint = 0.0f
);

Mirror   getProjectionMirror(int mirrorMode);
Rotation getProjectionRotation(int quarterTurns);

Block const* transformExpectedBlock(
    Block const*                   block,
    LegacyStructureSettings const& settings,
    bool                           identityTransform
);

Block const* transformExpectedBlock(Block const* block, Rotation rotation, Mirror mirror, bool identityTransform);

// Flattened connection blocks (fences, glass panes, iron bars, ...) keep
// their arm directions in derived states that real worlds maintain on
// neighbor updates while structure palettes never store them. Returns the
// block with its connections recomputed by the vanilla connection update
// for the neighborhood the caller sees at `position` (the projected virtual
// world while a tessellation scope is active, the real world otherwise), or
// `block` itself when it is not a connection block. The vanilla update also
// applies its result to the region, so the call runs with region writes
// suppressed (see ScopedRegionWriteSuppression) and only its return value
// is used.
Block const& withFlattenedConnections(
    Block const&    block,
    BlockSource&    region,
    BlockPos const& position
);

bool projectionStatesMatch(Block const& expected, Block const& actual);
bool projectionStatesMatch(Block const& expected, Block const& actual, IConstBlockSource const& region, BlockPos const& position);

[[nodiscard]] constexpr bool isVanillaSaplingType(std::string_view blockTypeName) {
    return blockTypeName.starts_with("minecraft:") && blockTypeName.ends_with("_sapling");
}

int  blockFrontFace(Block const& block);

BlockPos transformStructurePosition(
    structure::LoadedStructure::RenderBlock const& entry,
    structure::LoadedStructure const&              loaded,
    int                                             mirrorMode,
    int                                             rotation
);

BlockPos transformStructurePosition(
    BlockPos const&                           position,
    structure::LoadedStructure const&         loaded,
    int                                       mirrorMode,
    int                                       rotation
);

BlockPos inverseTransformStructurePosition(
    BlockPos const&                           position,
    structure::LoadedStructure const&         loaded,
    int                                       mirrorMode,
    int                                       rotation
);

bool isStructureCellCovered(
    structure::LoadedStructure const& loaded,
    BlockPos const&                    position
);

struct ProjectionCellBox { std::array<int, 3> minimum{}, maximum{}; };
// Exact integer bounds for event/mesh coordination, including an optional
// local halo. Float mesh bounds lose precision near world coordinate limits.
ProjectionWorldBounds projectionSectionCellWorldBounds(SubChunkKey const& key,
    structure::LoadedStructure const& loaded, std::array<long long, 3> const& origin,
    int mirror, int rotation, int halo = 0);
// World subchunk intersected with the transformed structure, returned in local
// cells (maximum exclusive). A local 16^3 tile need not align to the world grid.
std::optional<ProjectionCellBox> projectionSectionLocalIntersection(
    std::array<int, 3> const& section, structure::LoadedStructure const& loaded,
    BlockPos const& origin, int mirror, int rotation);

bool isLayerVisible(
    int layer,
    structure::LayerDisplayMode layerDisplayMode,
    int displayLayer,
    int materialIndex = -1,
    int secondaryMaterialIndex = -1,
    structure::LayerAxis layerAxis = structure::LayerAxis::Y
);

} // namespace lholo::projection::detail
