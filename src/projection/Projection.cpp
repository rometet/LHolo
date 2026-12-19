// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "projection/Projection.h"
#include "structure/ContainerPreview.h"
#include "place/VoxelRayAxis.h"
#include "projection/core/ProjectionCoordinateBounds.h"
#include "projection/ProjectionController.h"
#include "projection/ProjectionPickWorld.h"
#include "projection/core/ProjectionRules.h"
#include "projection/runtime/ProjectionProgress.h"
#include "projection/runtime/ProjectionLiveAnchor.h"
#include "projection/runtime/ProjectionSession.h"
#include "projection/runtime/ProjectionWorldEvents.h"
#include "projection/core/ProjectionState.h"
#include "projection/world/ProjectionQueries.h"
#include "projection/world/ProjectionVirtualWorld.h"
#include "projection/world/ProjectionWorldLookup.h"
#include "projection/hooks/ProjectionGameHooks.h"
#include "structure/StructureSession.h"

#include <functional>
#include <memory>
#include <tuple>
#include <vector>

#include "mc/client/player/LocalPlayer.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/level/material/Material.h"

namespace lholo::projection {
namespace {

bool projectionWorldViewMatches(detail::ProjectionState const& state, LocalPlayer& player) {
    // Present may publish the next structure before the opaque frame adopts it.
    // Retained cells must not drive placement during that handoff.
    auto const loaded = structure::detail::StructureSession::getInstance().loaded();
    return !detail::consumeWorldExitRequest() && !detail::projectionDimensionSourceDestroyed()
        && !detail::projectionWorldEventsFailed()
        && loaded && loaded == state.structure && loaded->generation == state.structureGeneration
        && state.level == &player.getLevel() && state.dimension == &player.getDimension();
}

} // namespace

bool installHook() {
    return detail::projectionController().installHooks();
}

void uninstallHook() {
    detail::projectionController().uninstallHooks();
}

void disable() {
    detail::projectionController().disableProjection();
}

float getOpacity() {
    return detail::ProjectionSession::getInstance().opacity();
}

void setOpacity(float opacity) {
    detail::ProjectionSession::getInstance().setOpacity(opacity);
}

float getCorrectionFillOpacity() {
    return detail::ProjectionSession::getInstance().correctionFillOpacity();
}

void setCorrectionFillOpacity(float opacity) {
    detail::ProjectionSession::getInstance().setCorrectionFillOpacity(opacity);
}

float getCorrectionOutlineOpacity() {
    return detail::ProjectionSession::getInstance().correctionOutlineOpacity();
}

void setCorrectionOutlineOpacity(float opacity) {
    detail::ProjectionSession::getInstance().setCorrectionOutlineOpacity(opacity);
}

float getComparisonStrength() {
    return detail::ProjectionSession::getInstance().comparisonStrength();
}

void setComparisonStrength(float strength) {
    detail::ProjectionSession::getInstance().setComparisonStrength(strength);
}

float getCorrectionOutlineWidth() {
    return detail::ProjectionSession::getInstance().correctionOutlineWidth();
}

void setCorrectionOutlineWidth(float width) {
    detail::ProjectionSession::getInstance().setCorrectionOutlineWidth(width);
}

bool getStructureBoundsEnabled() {
    return detail::ProjectionSession::getInstance().structureBoundsEnabled();
}

void setStructureBoundsEnabled(bool enabled) {
    detail::ProjectionSession::getInstance().setStructureBoundsEnabled(enabled);
}

bool getRegionBoundsEnabled() {
    return detail::ProjectionSession::getInstance().regionBoundsEnabled();
}

void setRegionBoundsEnabled(bool enabled) {
    detail::ProjectionSession::getInstance().setRegionBoundsEnabled(enabled);
}

bool getCorrectionSeeThrough() {
    return detail::ProjectionSession::getInstance().correctionSeeThrough();
}

void setCorrectionSeeThrough(bool enabled) {
    detail::ProjectionSession::getInstance().setCorrectionSeeThrough(enabled);
}

bool getMissingSeeThrough() {
    return detail::ProjectionSession::getInstance().missingSeeThrough();
}

void setMissingSeeThrough(bool enabled) {
    detail::ProjectionSession::getInstance().setMissingSeeThrough(enabled);
}

void requestNextStructureAnchor(int x, int y, int z) {
    detail::ProjectionSession::getInstance().requestAnchor(x, y, z);
}

void cancelNextStructureAnchorRequest() {
    detail::ProjectionSession::getInstance().cancelAnchorRequest();
}

std::optional<LiveProjectionAnchor> currentStructureAnchor() {
    return detail::liveAnchorPublication().current();
}

bool consumeWorldExitRequest() {
    return detail::consumeWorldExitRequest();
}

bool isDimensionSuspended() {
    return detail::ProjectionSession::getInstance().dimensionSuspended();
}

BuildProgress getBuildProgress() {
    return detail::getPublishedBuildProgress();
}

std::optional<MaterialProgressKey> getMaterialProgressKey() {
    return detail::ProjectionSession::getInstance().withLockedState(
        [](detail::ProjectionState& state, overlay::BoundsWireframe&)
            -> std::optional<MaterialProgressKey> {
            if (detail::projectionWorldEventsFailed() || !state.enabled || !state.structure || state.placementCoordinatesInvalid || state.placementBuildActive
                || !state.progressMaterialBaselineValid
                || !state.cachedLayerDisplayMode || !state.cachedLayerAxis
                || !state.initialCorrectionScan.complete()) {
                return std::nullopt;
            }
            return MaterialProgressKey{
                state.structureGeneration,
                state.activationGeneration,
                state.progressRevision,
                *state.cachedLayerDisplayMode,
                state.cachedDisplayLayer,
                *state.cachedLayerAxis,
                state.cachedRotation, state.cachedMirror,
                state.cachedOffsetX, state.cachedOffsetY, state.cachedOffsetZ,
            };
        }
    );
}

std::optional<MaterialProgressSnapshot> captureMaterialProgress(
    MaterialProgressKey const& expected,
    std::optional<MaterialProgressKey> const& previous
) {
    return detail::ProjectionSession::getInstance().withLockedState(
        [&expected, &previous](detail::ProjectionState& state, overlay::BoundsWireframe&)
            -> std::optional<MaterialProgressSnapshot> {
            auto const matches = !detail::projectionWorldEventsFailed() && state.enabled && state.structure && !state.placementCoordinatesInvalid && !state.placementBuildActive
                && state.progressMaterialBaselineValid
                && state.initialCorrectionScan.complete()
                && state.structureGeneration == expected.structureGeneration
                && state.activationGeneration == expected.activationGeneration
                && state.progressRevision == expected.progressRevision
                && state.cachedLayerDisplayMode == expected.layerDisplayMode
                && state.cachedDisplayLayer == expected.displayLayer
                && state.cachedLayerAxis == expected.layerAxis
                && state.cachedRotation == expected.rotation && state.cachedMirror == expected.mirror
                && state.cachedOffsetX == expected.offsetX
                && state.cachedOffsetY == expected.offsetY
                && state.cachedOffsetZ == expected.offsetZ;
            if (!matches) return std::nullopt;
            if (!state.progressMaterialTypePresent
                    || state.progressMaterialTypePresent->size()
                        != state.structure->renderBlocks.size())
                return std::nullopt;
            if (previous
                && previous->structureGeneration == expected.structureGeneration
                && previous->activationGeneration == expected.activationGeneration
                && previous->layerDisplayMode == expected.layerDisplayMode
                && previous->displayLayer == expected.displayLayer
                && previous->layerAxis == expected.layerAxis
                && previous->rotation == expected.rotation
                && previous->mirror == expected.mirror
                && previous->offsetX == expected.offsetX
                && previous->offsetY == expected.offsetY
                && previous->offsetZ == expected.offsetZ) {
                auto changes = materialChangesSince(
                    state.progressMaterialChanges, state.progressMaterialHistoryBaseRevision,
                    previous->progressRevision, expected.progressRevision);
                if (changes) {
                    MaterialProgressSnapshot snapshot{expected, state.structure};
                    snapshot.incremental = true;
                    snapshot.changes = std::move(*changes);
                    return snapshot;
                }
            }
            MaterialProgressSnapshot snapshot{expected, state.structure};
            snapshot.materialTypePresent = std::make_shared<MaterialPresence>(*state.progressMaterialTypePresent);
            return snapshot;
        }
    );
}

bool isLayerVisible(
    int layer,
    structure::LayerDisplayMode layerDisplayMode,
    int displayLayer,
    int materialIndex,
    int secondaryMaterialIndex,
    structure::LayerAxis layerAxis
) {
    return detail::isLayerVisible(
        layer, layerDisplayMode, displayLayer,
        materialIndex, secondaryMaterialIndex, layerAxis
    );
}

std::vector<BrokenProjectionCell> takeBrokenProjectionCells(LocalPlayer& player) {
    std::vector<BrokenProjectionCell> result;
    detail::ProjectionSession::getInstance().withLockedState(
        [&](detail::ProjectionState& state, overlay::BoundsWireframe&) {
            std::lock_guard lifecycleLock(detail::projectionWorldLifecycleMutex());
            if (!state.enabled || !state.structure || state.placementCoordinatesInvalid || state.placementBuildActive
                || !structure::detail::StructureSession::getInstance().visible()) return;
            if (!projectionWorldViewMatches(state, player)) return;
            result.swap(state.pendingBrokenCells);
        }
    );
    return result;
}

std::optional<structure::container_preview::Target> containerPreviewTarget(LocalPlayer& player) {
    std::shared_ptr<detail::ProjectionWorldLookup const> lookup;
    std::shared_ptr<structure::LoadedStructure const> source;
    detail::ProjectionSession::getInstance().withLockedState(
        [&](detail::ProjectionState& state, overlay::BoundsWireframe&) {
            std::lock_guard lifecycleLock(detail::projectionWorldLifecycleMutex());
            if (!state.enabled || !state.structure || !state.worldLookup ||
                state.placementCoordinatesInvalid || state.placementBuildActive ||
                !structure::detail::StructureSession::getInstance().visible() ||
                !projectionWorldViewMatches(state, player)) return;
            lookup=state.worldLookup;
            source=state.structure;
        });
    if(!lookup || !source)return {};
    auto const eye=player.getEyePos();
    auto const raw=player.getViewVector(1.f);
    auto const len=std::sqrt(raw.x*raw.x+raw.y*raw.y+raw.z*raw.z);
    if(!std::isfinite(len)||len<=0.f)return {};
    Vec3 const dir{raw.x/len,raw.y/len,raw.z/len};
    float const range=player.getPickRange();
    auto cell=detail::checkedVoxelRayOrigin({eye.x,eye.y,eye.z},{dir.x,dir.y,dir.z},range);
    if(!cell)return {};
    std::array<lholo::place::detail::VoxelRayAxis,3> axes{
        lholo::place::detail::voxelRayAxis(eye.x,(*cell)[0],dir.x),
        lholo::place::detail::voxelRayAxis(eye.y,(*cell)[1],dir.y),
        lholo::place::detail::voxelRayAxis(eye.z,(*cell)[2],dir.z)};
    auto& region=player.getDimensionBlockSource();
    for(int step=0;step<512;++step) {
        int i=0;
        if(axes[1].nextBoundary<axes[i].nextBoundary)i=1;
        if(axes[2].nextBoundary<axes[i].nextBoundary)i=2;
        auto& axis=axes[i];
        if(axis.nextBoundary>range || !axis.step)return {};
        (*cell)[i]+=axis.step;
        axis.nextBoundary+=axis.delta;
        auto [x,y,z]=*cell;
        BlockPos const pos{x,y,z};
        auto const key=std::tuple{x,y,z};
        auto const* expected=lookup->blockAt(key);
        auto const& actual=region.getBlock(pos);
        if(expected && !expected->isAir()) {
            // An actual block of a different type obstructs the blueprint.
            if(!actual.isAir() && actual.getTypeName()!=expected->getTypeName())return {};
            auto index=lookup->indexAt(key);
            if(!index || *index>=source->renderBlocks.size())return {};
            return structure::container_preview::Target{
                pos,expected->getTypeName(),source->renderBlocks[*index].blockEntityNbt};
        }
        if(!actual.isAir())return {};
    }
    return {};
}

ProjectionQuery queryProjection(LocalPlayer& player, BlockPos const& worldPos) {
    ProjectionQuery result{nullptr, false};
    detail::ProjectionSession::getInstance().withLockedState(
        [&](detail::ProjectionState& state, overlay::BoundsWireframe&) {
            std::lock_guard lifecycleLock(detail::projectionWorldLifecycleMutex());
            if (!state.enabled || !state.structure || state.placementCoordinatesInvalid || state.placementBuildActive
                || !structure::detail::StructureSession::getInstance().visible()) return;
            if (!projectionWorldViewMatches(state, player)) return;
            result = detail::queryProjectionCell(state, worldPos);
        }
    );
    return result;
}

std::optional<ProjectionPickWorld> captureProjectionPickWorld(LocalPlayer& player) {
    ProjectionPickWorld result;
    detail::ProjectionSession::getInstance().withLockedState(
        [&](detail::ProjectionState& state, overlay::BoundsWireframe&) {
            std::lock_guard lifecycleLock(detail::projectionWorldLifecycleMutex());
            if (!state.enabled || !state.structure || !state.worldLookup
                || !state.expectedWorldBlockActors
                || state.placementCoordinatesInvalid || state.placementBuildActive
                || !structure::detail::StructureSession::getInstance().visible()) return;
            if (!projectionWorldViewMatches(state, player)) return;
            result.lookup = state.worldLookup;
            result.actors = state.expectedWorldBlockActors;
            result.region = &player.getDimensionBlockSource();
        }
    );
    if (!result.lookup || !result.actors || !result.region) return std::nullopt;
    return result;
}

bool withProjectionPickWorld(
    ProjectionPickWorld const& world,
    std::function<void()> const& action
) {
    if (!action || !world.lookup || !world.actors || !world.region) return false;
    // The native pick substitutes ghost blocks through BlockSource reads.
    // Without those hooks the ghost would resolve to air and the pick would
    // silently do nothing, so refuse to run the action.
    if (!detail::projectionBlockQueryHookActive()) return false;
    // Keep the captured immutable view alive and expose it to BlockSource
    // queries only for the synchronous native call, pinned to the local
    // player's region. The projection lock is not held while Minecraft's pick
    // block runs, so inventory/network callbacks cannot deadlock against
    // projection state.
    detail::ScopedTessellationBlocks projectedWorld{
        *world.lookup, *world.actors, nullptr, world.region};
    action();
    return true;
}

ProjectionQuery queryPlacementProjection(LocalPlayer& player, BlockPos const& worldPos) {
    // The correction comparison is updated asynchronously/incrementally.
    // Placement can use the same current client world state that its native
    // planner and transaction validation already use, without waiting for
    // a stale 'Correct' / 'Unknown' cache entry to become 'Missing'.
    // queryProjection still gates on the active visible schematic, dimension
    // and world lifecycle; this never exposes a hidden or unloaded schematic.
    auto result = queryProjection(player, worldPos);
    if (result.block && !result.missing
        && player.getDimensionBlockSource().getBlock(worldPos).isAir()) {
        result.missing = true;
    }
    return result;
}

ProjectionQuery queryEasyPlaceColumnCell(LocalPlayer& player, BlockPos const& worldPos) {
    ProjectionQuery result{nullptr, false};
    detail::ProjectionSession::getInstance().withLockedState(
        [&](detail::ProjectionState& state, overlay::BoundsWireframe&) {
            std::lock_guard lifecycleLock(detail::projectionWorldLifecycleMutex());
            if (!state.enabled || !state.structure || !state.worldLookup
                || state.placementCoordinatesInvalid || state.placementBuildActive
                || !structure::detail::StructureSession::getInstance().visible()) return;
            if (!projectionWorldViewMatches(state, player)) return;
            // Hidden-material or side-slice modes must never silently place
            // blocks outside their explicitly selected material/axis.
            if (!state.cachedLayerAxis) return;
            auto const axis = *state.cachedLayerAxis;
            if (axis != structure::LayerAxis::Y
                && axis != structure::LayerAxis::BottomToTop
                && axis != structure::LayerAxis::TopToBottom) return;
            auto const key = std::tuple{worldPos.x, worldPos.y, worldPos.z};
            Block const* block = state.worldLookup->blockAtAnyLayer(key);
            if (block && !block->getBlockType().mMaterial.get().mLiquid) {
                result.block = block;
            }
        }
    );
    if (result.block) {
        // No correction-cache dependency: hidden-layer correction states are
        // intentionally marked Correct and are unsuitable for placement.
        result.missing = player.getDimensionBlockSource().getBlock(worldPos).isAir();
    }
    return result;
}

std::vector<RangeCandidate> queryMissingCellsInRange(LocalPlayer& player, Vec3 const& center, float radius) {
    std::vector<RangeCandidate> result;
    detail::ProjectionSession::getInstance().withLockedState(
        [&](detail::ProjectionState& state, overlay::BoundsWireframe&) {
            std::lock_guard lifecycleLock(detail::projectionWorldLifecycleMutex());
            if (!state.enabled || !state.structure || state.placementCoordinatesInvalid || state.placementBuildActive
                || !structure::detail::StructureSession::getInstance().visible()) return;
            if (!projectionWorldViewMatches(state, player)) return;
            result = detail::queryMissingProjectionCells(state, center, radius);
        }
    );
    return result;
}

} // namespace lholo::projection
