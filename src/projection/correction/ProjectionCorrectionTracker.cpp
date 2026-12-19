// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

#include "projection/correction/ProjectionCorrectionTracker.h"
#include "projection/world/CorrectionWorldReader.h"
#include "projection/correction/CorrectionMeshRules.h"
#include "projection/correction/CorrectionCellClassification.h"
#include "projection/correction/ExtraCellRegistration.h"
#include <utility>

#include "block/BlockPlacementRules.h"
#include "projection/core/ProjectionRules.h"
#include "projection/core/ProjectionState.h"
#include "projection/runtime/ProjectionWorldEvents.h"
#include "structure/StructureLoader.h"
#include "structure/MaterialTypePresence.h"
#include "structure/MaterialObservation.h"
#include "structure/NativeMaterialQuantity.h"
#include "structure/Verification.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <array>
#include <cassert>
#include <stdexcept>
#include <string_view>
#include <tuple>

#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/level/levelgen/structure/LegacyStructureSettings.h"

namespace lholo::projection::detail {
namespace {

SubChunkKey localSectionKey(BlockPos const& position) {
    return correctionSectionKey(position.x, position.y, position.z);
}

// Extra-only correction sections share the same section index as every
// renderer-owned stream. Publishing only a subset creates an out-of-range
// section which cannot build and may crash downstream indexing.
bool sectionStorageAligned(ProjectionState const& state) {
    auto const count = state.sections.size();
    return state.localSectionKeys.size() == count
        && state.sectionBlockIndices.size() == count
        && state.sectionExtraBlockPositions.size() == count
        && state.warningFillSectionMeshes.size() == count
        && state.correctionOutlineSectionMeshes.size() == count
        && state.wrongFillSectionMeshes.size() == count
        && state.wrongOutlineSectionMeshes.size() == count
        && state.nativeLiquidSectionMeshes.size() == count
        && state.praxisCompatLiquidSections.size() == count
        && state.liquidProxySectionMeshes.size() == count
        && state.nativeLiquidSectionCellCounts.size() == count
        && state.liquidProxySectionCellCounts.size() == count
        && state.blockEntityPlaceholderSectionMeshes.size() == count;
}

std::size_t ensureCorrectionSection(
    ProjectionState& state,
    BlockPos const&  position,
    BlockPos const&  transformedPosition
) {
    // Do not extend a partially failed epoch. The correction callback boundary
    // will invalidate it and request a clean projection reload.
    if (!sectionStorageAligned(state))
        throw std::runtime_error("correction section storage is not aligned");

    auto const key = localSectionKey(position);
    if (auto const found = state.localSectionIndices.find(key);
        found != state.localSectionIndices.end()) {
        if (found->second >= state.sections.size())
            throw std::out_of_range("correction section index is invalid");
        if (state.sectionBlockIndices[found->second].empty()) {
            state.sections[found->second].center = Vec3{
                static_cast<float>(transformedPosition.x) + 0.5f,
                static_cast<float>(transformedPosition.y) + 0.5f,
                static_cast<float>(transformedPosition.z) + 0.5f,
            };
        }
        return found->second;
    }

    auto const section = state.sections.size();
    SectionState sectionState;
    sectionState.buildBounds = projectionSectionBounds(
        key, *state.structure, state.cachedMirror, state.cachedRotation
    );
    sectionState.center = Vec3{
        static_cast<float>(transformedPosition.x) + 0.5f,
        static_cast<float>(transformedPosition.y) + 0.5f,
        static_cast<float>(transformedPosition.z) + 0.5f,
    };
    sectionState.dirty = true;
    sectionState.requestedRevision = 1;

    auto rollback = [&] {
        state.sections.resize(section);
        state.localSectionKeys.resize(section);
        state.sectionBlockIndices.resize(section);
        state.sectionExtraBlockPositions.resize(section);
        state.warningFillSectionMeshes.resize(section);
        state.correctionOutlineSectionMeshes.resize(section);
        state.wrongFillSectionMeshes.resize(section);
        state.wrongOutlineSectionMeshes.resize(section);
        state.nativeLiquidSectionMeshes.resize(section);
        state.praxisCompatLiquidSections.resize(section);
        state.liquidProxySectionMeshes.resize(section);
        state.nativeLiquidSectionCellCounts.resize(section);
        state.liquidProxySectionCellCounts.resize(section);
        state.blockEntityPlaceholderSectionMeshes.resize(section);
    };

    try {
        // Reserve every owner before appending to maintain the index invariant
        // even when one of the native/standard allocations fails.
        auto const size = section + 1;
        state.sections.reserve(size);
        state.localSectionKeys.reserve(size);
        state.sectionBlockIndices.reserve(size);
        state.sectionExtraBlockPositions.reserve(size);
        state.warningFillSectionMeshes.reserve(size);
        state.correctionOutlineSectionMeshes.reserve(size);
        state.wrongFillSectionMeshes.reserve(size);
        state.wrongOutlineSectionMeshes.reserve(size);
        state.nativeLiquidSectionMeshes.reserve(size);
        state.praxisCompatLiquidSections.reserve(size);
        state.liquidProxySectionMeshes.reserve(size);
        state.nativeLiquidSectionCellCounts.reserve(size);
        state.liquidProxySectionCellCounts.reserve(size);
        state.blockEntityPlaceholderSectionMeshes.reserve(size);

        state.sections.push_back(std::move(sectionState));
        state.localSectionKeys.push_back(key);
        state.sectionBlockIndices.emplace_back();
        state.sectionExtraBlockPositions.emplace_back();
        state.warningFillSectionMeshes.emplace_back();
        state.correctionOutlineSectionMeshes.emplace_back();
        state.wrongFillSectionMeshes.emplace_back();
        state.wrongOutlineSectionMeshes.emplace_back();
        state.nativeLiquidSectionMeshes.emplace_back();
        state.praxisCompatLiquidSections.emplace_back();
        state.liquidProxySectionMeshes.emplace_back();
        state.nativeLiquidSectionCellCounts.emplace_back();
        state.liquidProxySectionCellCounts.emplace_back();
        state.blockEntityPlaceholderSectionMeshes.emplace_back();

        // The lookup becomes visible only after all parallel storage exists.
        auto const [found, inserted] = state.localSectionIndices.emplace(key, section);
        if (!inserted) {
            rollback();
            return found->second;
        }
        return section;
    } catch (...) {
        rollback();
        throw;
    }
}

} // namespace

CorrectionProgressChanges updateCorrectionTracker(ProjectionState& state, BlockSource& region,
                                                  LegacyStructureSettings const& transformSettings, int mirrorMode,
                                                  int rotationTurns, int offsetX, int offsetY, int offsetZ,
                                                  structure::LayerDisplayMode layerDisplayMode, int displayLayer,
                                                  structure::LayerAxis layerAxis, Vec3 const& cameraPosition,
                                                  CorrectionWorkKind work, CorrectionFrameBudget& budget) {
    CorrectionProgressChanges changes;
    if (!state.structure || !state.worldLookup)
        return changes;
    auto const count = state.structure->renderBlocks.size();
    if (state.missingLayers.size() < count || state.correctionStates.size() < count
        || state.progressCorrect.size() < count || !state.progressMaterialTypePresent
        || state.progressMaterialTypePresent->size() < count
        || state.progressErrorKind.size() < count || state.blockToSection.size() < count)
        throw std::runtime_error("correction cell storage is not aligned");
    struct DirtySection {
        std::size_t section;
        bool models;
    };
    std::array<DirtySection, CorrectionQuantum * 7> dirtySections;
    std::size_t dirtyCount{};
    auto const markDirty = [&](std::size_t section, bool models = false) {
        assert(dirtyCount < dirtySections.size());
        dirtySections[dirtyCount++] = {section, models};
    };
    bool const identityTransform = mirrorMode == 0 && rotationTurns == 0;
    CorrectionWorldReader worldReader{region};
    auto const findCell = [&](int x, int y, int z) {
        return findIndexedCorrectionCell(state.localSectionIndices, state.correctionIndex, state.sectionBlockIndices, x,
                                         y, z);
    };

    auto const updateCorrection = [&](std::size_t index) {
        auto const& entry = state.structure->renderBlocks[index];
        auto const visible = isLayerVisible(
            projectionLayer(*state.structure, entry, layerAxis, mirrorMode, rotationTurns),
            layerDisplayMode, displayLayer, entry.materialIndex, entry.liquidMaterialIndex, layerAxis);
        auto const transformed = transformStructurePosition(entry, *state.structure, mirrorMode, rotationTurns);
        BlockPos const position{state.anchor.x + offsetX + transformed.x, state.anchor.y + offsetY + transformed.y,
                                state.anchor.z + offsetZ + transformed.z};
        std::uint8_t observation = state.progressMaterialTypePresent->at(index);
        auto classify = [&]() -> ClassifiedCorrectionCell {
            auto const* expected = transformExpectedBlock(entry.block, transformSettings, identityTransform);
            auto const* expectedLiquid = transformExpectedBlock(entry.liquid, transformSettings, identityTransform);
            // The uniform-air fast path must still respect unloaded chunks,
            // placeholder palette entries, and body/liquid material semantics.
            if (worldReader.empty(position)) {
                ++state.correctionEmptyFastCells;
                bool const ready = region.areChunksFullyLoaded(position, 0)
                    && (!expected || !structure::placeholderBlock(expected->getTypeName()))
                    && (!expectedLiquid || !structure::placeholderBlock(expectedLiquid->getTypeName()));
                if (ready) observation = structure::materialObservation(0, false);
                bool const bodyMissing = expected != nullptr;
                bool const liquidMissing = expectedLiquid != nullptr;
                return classifyCorrectionCell({ready, expected != nullptr, expectedLiquid != nullptr,
                    bodyMissing, liquidMissing, false, false, false, true, true});
            }

            auto const& actual = region.getBlock(position);
            auto const isBubbleColumn = (expected && expected->getTypeName() == "minecraft:bubble_column") ||
                                        (actual.getTypeName() == "minecraft:bubble_column");
            auto const& actualLiquid =
                isBubbleColumn ? region.getExtraBlock(position) : region.getLiquidBlock(position);
            auto const bodyMissing = expected && actual.isAir();
            auto const liquidMissing = expectedLiquid && actualLiquid.isAir();
            auto const bodyTypeWrong =
                expected && !actual.isAir() &&
                block::placeableBaseName(actual.getTypeName()) != block::placeableBaseName(expected->getTypeName());
            auto const liquidTypeWrong =
                expectedLiquid && !actualLiquid.isAir() && actualLiquid.getTypeName() != expectedLiquid->getTypeName();
            auto const liquidCellOccupiedBySolid =
                !expected && expectedLiquid && !actual.isAir() && actual.getTypeName() != expectedLiquid->getTypeName();
            bool const ready = region.areChunksFullyLoaded(position, 0)
                && !structure::placeholderBlock(actual.getTypeName())
                && (!expectedLiquid || !structure::placeholderBlock(actualLiquid.getTypeName()))
                && (!expected || !structure::placeholderBlock(expected->getTypeName()))
                && (!expectedLiquid || !structure::placeholderBlock(expectedLiquid->getTypeName()));
            if (ready) {
                auto const body = structure::observedBodyMaterial(expected, actual, !bodyTypeWrong && !bodyMissing);
                // The world can use either stationary or flowing runtime IDs
                // for the same fluid. Only a different body is a solid obstacle.
                bool const sameFluidBody = expectedLiquid && structure::materialFluid(actual.getTypeName())
                    && block::materialKey(actual.getTypeName())==block::materialKey(expectedLiquid->getTypeName());
                bool const liquid = expectedLiquid && !liquidMissing && (!liquidCellOccupiedBySolid || sameFluidBody) &&
                    (structure::materialFluid(expectedLiquid->getTypeName())
                        ? structure::materialFluidSource(actualLiquid) &&
                          block::materialKey(expectedLiquid->getTypeName()) == block::materialKey(actualLiquid.getTypeName())
                        : !liquidTypeWrong);
                observation = structure::materialObservation(body, liquid);
            }
            bool bodyMatches = true, liquidMatches = true;
            if (ready && !bodyMissing && !liquidMissing && !bodyTypeWrong && !liquidTypeWrong
                && !liquidCellOccupiedBySolid) {
                if (expected)
                    bodyMatches = projectionStatesMatch(
                        withFlattenedConnections(*expected, region, position), actual, region, position);
                if (expectedLiquid)
                    liquidMatches = projectionStatesMatch(*expectedLiquid, actualLiquid);
            }
            return classifyCorrectionCell({
                ready, expected != nullptr, expectedLiquid != nullptr,
                bodyMissing, liquidMissing, bodyTypeWrong, liquidTypeWrong,
                liquidCellOccupiedBySolid, bodyMatches, liquidMatches
            });
        };
        auto const classification = classify();
        auto const nextState = classification.correction;
        auto const previousMaterial = state.progressMaterialTypePresent->at(index);
        auto const materialPresent = observation;
        if (previousMaterial != materialPresent) {
            state.progressMaterialTypePresent->set(index,materialPresent);
            ++state.progressRevision;
            recordMaterialProgressChange(
                state.progressMaterialChanges, state.progressMaterialHistoryBaseRevision,
                state.progressRevision,
                {state.progressRevision, index, previousMaterial, materialPresent});
        }
        auto const previousMissingLayers = state.missingLayers[index];
        state.missingLayers[index] = classification.missingLayers;
        auto const nowCorrect = nextState == CorrectionState::Correct;
        auto const previousState = state.correctionStates.get(index);
        // Progress bitsets remain authoritative across region reuse and layer changes.
        auto const wasCorrect = state.progressCorrect[index] != 0;
        if (nowCorrect != wasCorrect) {
            state.progressCorrect[index] = nowCorrect ? 1 : 0;
            ++state.progressRevision;
            if (nowCorrect)
                ++state.progressCorrectCount;
            else if (state.progressCorrectCount != 0)
                --state.progressCorrectCount;
            changes.overall = true;
            if (visible) {
                if (nowCorrect)
                    ++state.progressVisibleCorrectCount;
                else if (state.progressVisibleCorrectCount != 0)
                    --state.progressVisibleCorrectCount;
                changes.visible = true;
            }
        }
        auto const nextErrorKind = correctionProgressErrorKind(nextState, visible);
        auto const previousErrorKind = state.progressErrorKind[index];
        if (nextErrorKind != previousErrorKind) {
            if (previousErrorKind == 1 && state.progressWrongTypeCount != 0)
                --state.progressWrongTypeCount;
            else if (previousErrorKind == 2 && state.progressWrongStateCount != 0)
                --state.progressWrongStateCount;
            if (nextErrorKind == 1)
                ++state.progressWrongTypeCount;
            else if (nextErrorKind == 2)
                ++state.progressWrongStateCount;
            state.progressErrorKind[index] = nextErrorKind;
            changes.errors = true;
        }
        state.initialCorrectionScan.record(index);
        if (state.initialCorrectionScan.complete()) state.progressMaterialBaselineValid = true;
        // Store truth even in hidden layers; visibility only affects mesh
        // consumption. Their world events must still maintain total progress.
        auto const stateChanged = state.correctionStates.set(index, nextState);
        if (!visible)
            return;
        if (stateChanged || previousMissingLayers != classification.missingLayers) {
            bool models = correctionNeedsModelUpdate(previousState, nextState)
                || previousMissingLayers != classification.missingLayers;
            markDirty(state.correctionStates.section(index), models);
            // A missing-cell shell omits faces shared with adjacent missing
            // cells. If either side changes, both section meshes may need an
            // exposed face added or removed (including across 16^3 borders).
            constexpr int neighbors[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
            for (auto const& delta : neighbors) {
                auto const neighbor = state.worldLookup->indexAt(
                    std::tuple{position.x + delta[0], position.y + delta[1], position.z + delta[2]});
                if (neighbor) {
                    markDirty(state.correctionStates.section(*neighbor), models);
                }
            }
        }
    };

    auto const updateExtra = [&](BlockPos const& localPosition, BlockPos const& worldPosition, bool visible) {
        auto const key = SubChunkKey{localPosition.x, localPosition.y, localPosition.z};
        bool empty = worldReader.empty(worldPosition);
        if (empty)
            ++state.correctionEmptyFastCells;
        // Preserve the Count Extras toggle, layer visibility, loaded-chunk
        // filter and placeholder exclusion from the pre-port implementation.
        bool isExtra = false;
        if (state.cachedCountExtras && visible && !empty
            && region.areChunksFullyLoaded(worldPosition, 0)) {
            auto const& actual = region.getBlock(worldPosition);
            isExtra = !actual.isAir() && !structure::placeholderBlock(actual.getTypeName());
        }
        auto const detected = state.detectedExtraBlockPositions.find(key);
        if (isExtra != (detected != state.detectedExtraBlockPositions.end())) {
            if (isExtra) {
                state.detectedExtraBlockPositions.insert(key);
                ++state.detectedExtraSectionCounts[localSectionKey(localPosition)];
                ++state.progressExtraCount;
            } else {
                state.detectedExtraBlockPositions.erase(detected);
                auto count = state.detectedExtraSectionCounts.find(localSectionKey(localPosition));
                if (count == state.detectedExtraSectionCounts.end() || count->second == 0
                    || state.progressExtraCount == 0)
                    throw std::runtime_error("extra correction count invariant lost");
                if (--count->second == 0)
                    state.detectedExtraSectionCounts.erase(count);
                --state.progressExtraCount;
            }
            changes.errors = true;
        }

        bool const shouldRender = isExtra && visible;
        auto const rendered = state.extraBlockPositions.find(key);
        if (shouldRender == (rendered != state.extraBlockPositions.end()))
            return;

        std::size_t section{};
        if (shouldRender) {
            auto const transformedPosition =
                transformStructurePosition(localPosition, *state.structure, mirrorMode, rotationTurns);
            section = ensureCorrectionSection(state, localPosition, transformedPosition);
            // The global and per-section indexes are one logical write.
            // Restore the transactional helper from the pre-port tracker.
            registerExtraCell(state.extraBlockPositions, state.sectionExtraBlockPositions[section], key);
        } else {
            auto const sectionFound = state.localSectionIndices.find(localSectionKey(localPosition));
            if (sectionFound == state.localSectionIndices.end())
                return;
            section = sectionFound->second;
            state.extraBlockPositions.erase(rendered);
            state.sectionExtraBlockPositions[section].erase(key);
        }
        // This cell is absent from the projected-world map. Native connection
        // tessellators can therefore read its real block through the fallback.
        markDirty(section, true);
        constexpr int neighbors[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
        for (auto const& delta : neighbors) {
            BlockPos const neighbor{
                localPosition.x + delta[0],
                localPosition.y + delta[1],
                localPosition.z + delta[2],
            };
            auto const found = state.localSectionIndices.find(localSectionKey(neighbor));
            if (found != state.localSectionIndices.end())
                markDirty(found->second, true);
        }
    };

    auto const localFromWorld = [&](BlockPos const& world) -> std::optional<BlockPos> {
        auto x = static_cast<long long>(world.x) - state.anchor.x - offsetX;
        auto y = static_cast<long long>(world.y) - state.anchor.y - offsetY;
        auto z = static_cast<long long>(world.z) - state.anchor.z - offsetZ;
        bool rotated = (rotationTurns & 1) != 0;
        if (x < 0 || x >= (rotated ? state.structure->sizeZ : state.structure->sizeX) || y < 0 ||
            y >= state.structure->sizeY || z < 0 || z >= (rotated ? state.structure->sizeX : state.structure->sizeZ))
            return std::nullopt;
        return inverseTransformStructurePosition(
            BlockPos{static_cast<int>(x), static_cast<int>(y), static_cast<int>(z)}, *state.structure, mirrorMode,
            rotationTurns);
    };
    auto const checkWorld = [&](BlockPos const& world, std::uint64_t destroyedAt) {
        auto localResult = localFromWorld(world);
        if (!localResult)
            return;
        auto const& local = *localResult;
        auto found = findCell(local.x, local.y, local.z);
        if (found) {
            if (destroyedAt)
                state.pendingBrokenCells.push_back({world.x, world.y, world.z, destroyedAt});
            updateCorrection(*found);
        } else if (isStructureCellCovered(*state.structure, local)) {
            bool visible = isLayerVisible(
                projectionLayer(*state.structure, local, layerAxis, mirrorMode, rotationTurns),
                layerDisplayMode, displayLayer, -1, -1, layerAxis);
            updateExtra(local, world, visible);
        }
    };

    if (work == CorrectionWorkKind::Event) {
        for (std::size_t i = 0; i < CorrectionQuantum && !state.correctionEvents.empty(); ++i) {
            if (!budget.tryConsume())
                break;
            auto event = *state.correctionEvents.front();
            state.correctionEvents.pop();
            checkWorld(BlockPos{event.position[0], event.position[1], event.position[2]}, event.destroyedAt);
        }
    } else if (work == CorrectionWorkKind::Loaded) {
        if (auto refresh = state.correctionSubChunks.front()) {
            auto limit = std::min(CorrectionQuantum, 4096 - refresh->cell);
            std::size_t processed{};
            while (processed < limit && budget.tryConsume()) {
                auto cell = refresh->cell + processed++;
                checkWorld(BlockPos{refresh->position[0] * 16 + static_cast<int>(cell >> 8),
                                    refresh->position[1] * 16 + static_cast<int>((cell >> 4) & 15),
                                    refresh->position[2] * 16 + static_cast<int>(cell & 15)},
                           0);
            }
            if (processed)
                state.correctionSubChunks.advance(processed);
        }
    } else if (work == CorrectionWorkKind::Initial) {
        bool rotated = (rotationTurns & 1) != 0;
        auto relative = [](float camera, int anchor, int offset, int size) {
            return static_cast<int>(std::clamp(std::floor(static_cast<double>(camera) - anchor - offset), 0.0,
                                               static_cast<double>(std::max(0, size - 1))));
        };
        auto localCamera = inverseTransformStructurePosition(
            BlockPos{relative(cameraPosition.x, state.anchor.x, offsetX,
                              rotated ? state.structure->sizeZ : state.structure->sizeX),
                     relative(cameraPosition.y, state.anchor.y, offsetY, state.structure->sizeY),
                     relative(cameraPosition.z, state.anchor.z, offsetZ,
                              rotated ? state.structure->sizeX : state.structure->sizeZ)},
            *state.structure, mirrorMode, rotationTurns);
        std::optional<std::size_t> nearby;
        if (auto found = state.localSectionIndices.find(localSectionKey(localCamera));
            found != state.localSectionIndices.end())
            nearby = found->second;
        auto selected = state.correctionScan.select(
            [&](std::size_t section) {
                auto const& target = state.sections[section];
                auto dx = target.center.x + static_cast<float>(state.anchor.x + offsetX) - cameraPosition.x;
                auto dy = target.center.y + static_cast<float>(state.anchor.y + offsetY) - cameraPosition.y;
                auto dz = target.center.z + static_cast<float>(state.anchor.z + offsetZ) - cameraPosition.z;
                float distance = dx * dx + dy * dy + dz * dz;
                bool visible = state.correctionStates.sectionVisible(section);
                return CorrectionPriority{!visible              ? 3
                                          : distance <= 32 * 32 ? 0
                                          : target.buildVisible ? 1
                                                                : 2,
                                          distance};
            },
            nearby);
        if (selected) {
            auto const& indices = state.sectionBlockIndices[*selected];
            auto offset = state.correctionScan.offset(*selected);
            auto limit = std::min(CorrectionQuantum, indices.size() - offset);
            std::size_t processed{};
            while (processed < limit && budget.tryConsume())
                updateCorrection(indices[offset + processed++]);
            if (processed)
                state.correctionScan.advance(*selected, processed, indices.size());
        }
    } else {
        for (std::size_t processed = 0; processed < CorrectionQuantum && !state.extraScan.complete(); ++processed) {
            if (!budget.tryConsume())
                break;
            auto cell = state.extraScan.step(state.structure->regions, [&](std::array<int, 3> const& section) {
                auto found = state.localSectionIndices.find(std::tuple{section[0], section[1], section[2]});
                return found != state.localSectionIndices.end() && found->second < state.correctionIndex.size()
                           ? state.correctionIndex[found->second].mask()
                           : CorrectionCellMask{};
            });
            if (!cell)
                continue;
            BlockPos local{(*cell)[0], (*cell)[1], (*cell)[2]};
            auto transformed = transformStructurePosition(local, *state.structure, mirrorMode, rotationTurns);
            BlockPos world{state.anchor.x + offsetX + transformed.x, state.anchor.y + offsetY + transformed.y,
                           state.anchor.z + offsetZ + transformed.z};
            bool visible = isLayerVisible(
                projectionLayer(*state.structure, local, layerAxis, mirrorMode, rotationTurns),
                layerDisplayMode, displayLayer, -1, -1, layerAxis);
            updateExtra(local, world, visible);
            // A tile with previously detected extras must visit those cells to
            // remove their counts/meshes. Fresh empty tiles may skip in bulk.
            if (!worldReader.empty(world) || state.detectedExtraSectionCounts.contains(localSectionKey(local)))
                continue;
            auto origin = BlockPos{state.anchor.x + offsetX, state.anchor.y + offsetY, state.anchor.z + offsetZ};
            if (auto box = projectionSectionLocalIntersection(worldReader.emptySection(), *state.structure, origin,
                                                              mirrorMode, rotationTurns))
                state.correctionEmptyFastCells += state.extraScan.eraseBox(box->minimum, box->maximum);
        }
    }
    // One revision per affected section per quantum, including shared faces.
    // This also preserves the interactivity priority until a matching upload.
    auto dirtyEnd = dirtySections.begin() + dirtyCount;
    std::sort(dirtySections.begin(), dirtyEnd, [](auto const& a, auto const& b) { return a.section < b.section; });
    for (auto it = dirtySections.begin(); it != dirtyEnd;) {
        auto section = it->section;
        bool models{};
        do {
            models = models || it->models;
            ++it;
        } while (it != dirtyEnd && it->section == section);
        auto& target = state.sections[section];
        target.dirty = target.incrementalDirty = true;
        target.interactiveDirty = target.interactiveDirty || work == CorrectionWorkKind::Event;
        target.modelDirty = target.modelDirty || models;
        ++target.requestedRevision;
    }
    state.correctionEmptyProbes += worldReader.probes();
    return changes;
}

} // namespace lholo::projection::detail
