// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "structure/ProjectionEditApply.h"

#include <algorithm>
#include <limits>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

namespace lholo::structure {
namespace {

// XYZ ordering is the invariant every consumer relies on: `StructureBlocks`
// binary-searches it, the section builder indexes it, and the correction store
// derives its cell slots from it. Rebuild through the same ordering.
using SortKey = std::tuple<int, int, int>;

SortKey sortKey(StructureBlock const& value) { return {value.x, value.y, value.z}; }

} // namespace

ProjectionEditApplyResult applyProjectionEdits(
    std::shared_ptr<LoadedStructure const> const& base,
    ProjectionEditModel const&                    edits,
    EditCellResolver const&                       resolve,
    std::uint64_t                                 nextGeneration
) {
    ProjectionEditApplyResult result;
    if (!base) return result;
    if (!edits.bound() || !edits.dirty() || edits.generation() != base->generation) {
        // Nothing to do, or the overlay belongs to another structure. Returning
        // the base unchanged is the only safe answer: applying a stale overlay
        // would silently rewrite the wrong blueprint.
        result.structure = base;
        return result;
    }
    if (nextGeneration == 0 || nextGeneration == base->generation) {
        result.structure = base;
        return result;
    }

    // Collect the overlay into a sorted, de-duplicated cell map first. The
    // overlay is already unique per cell and iterated in ascending order, so
    // this is O(edits) rather than O(volume): a handful of edits on a large
    // blueprint must not scan every cell.
    std::map<SortKey, std::optional<StructureBlock>> overlay;
    edits.forEachEdited([&](Cell local, EditBlockRef value) {
        if (value == nullptr) {
            overlay.emplace(SortKey{
                static_cast<int>(local.x), static_cast<int>(local.y), static_cast<int>(local.z)},
                std::nullopt);
            return;
        }
        auto replacement = resolve ? resolve(local) : std::nullopt;
        if (!replacement) {
            ++result.unresolved;
            return;
        }
        // The resolver must not move the cell: the overlay is keyed by local
        // coordinate and the merge relies on that.
        replacement->x = static_cast<int>(local.x);
        replacement->y = static_cast<int>(local.y);
        replacement->z = static_cast<int>(local.z);
        overlay.emplace(SortKey{
            static_cast<int>(local.x), static_cast<int>(local.y), static_cast<int>(local.z)},
            std::move(replacement));
    });
    if (overlay.empty()) {
        result.structure = base;
        return result;
    }

    auto edited = std::make_shared<LoadedStructure>();
    edited->sourcePath = base->sourcePath;
    edited->sourceWorldOrigin = base->sourceWorldOrigin;
    edited->sizeX = base->sizeX;
    edited->sizeY = base->sizeY;
    edited->sizeZ = base->sizeZ;
    edited->volume = base->volume;
    edited->paletteEntries = base->paletteEntries;
    edited->regions = base->regions;
    edited->sourceRegions = base->sourceRegions;
    edited->generation = nextGeneration;
    // The edited view is a new source of truth: it must not borrow the base's
    // per-region arrays, because those still describe the unedited cells.
    edited->sourceBacking.reset();
    edited->disjointSourceOwners.clear();

    auto const baseCount = base->renderBlocks.size();
    edited->renderBlocks.reserve(baseCount + overlay.size());
    auto overlayIt = overlay.begin();
    auto const overlayEnd = overlay.end();
    auto flushOverlayBefore = [&](SortKey const& limit) {
        while (overlayIt != overlayEnd && overlayIt->first < limit) {
            if (overlayIt->second) {
                edited->renderBlocks.push_back(*overlayIt->second);
                ++result.applied;
            } else {
                ++result.erased;
            }
            ++overlayIt;
        }
    };
    for (std::size_t index = 0; index < baseCount; ++index) {
        auto const& entry = base->renderBlocks[index];
        auto const key = sortKey(entry);
        flushOverlayBefore(key);
        // An overlay entry for this exact cell replaces the base cell.
        if (overlayIt != overlayEnd && overlayIt->first == key) {
            if (overlayIt->second) {
                edited->renderBlocks.push_back(*overlayIt->second);
                ++result.applied;
            } else {
                ++result.erased;
            }
            ++overlayIt;
            continue;
        }
        edited->renderBlocks.push_back(entry);
    }
    flushOverlayBefore(SortKey{
        std::numeric_limits<int>::max(),
        std::numeric_limits<int>::max(),
        std::numeric_limits<int>::max()});

    edited->primaryBlocks = edited->renderBlocks.size();
    edited->secondaryBlocks = base->secondaryBlocks;
    edited->materialCount = base->materialCount;
    result.structure = std::move(edited);
    return result;
}

} // namespace lholo::structure
