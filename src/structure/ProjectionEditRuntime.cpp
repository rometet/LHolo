// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "structure/ProjectionEditRuntime.h"

#include "structure/ProjectionEditAnchor.h"
#include "structure/ProjectionEditApply.h"
#include "structure/StructureLoader.h"
#include "structure/StructureSession.h"
#include "structure/formats/StructureFormatLoaders.h"

#include "projection/Projection.h"

#include "block/BlockStateRead.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/world/level/block/Block.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace lholo::structure::edit {
namespace {

std::mutex gMutex;
ProjectionEditModel gModel;
// Resolved block identities are engine-owned and stable for the lifetime of the
// registry, but the cache is still dropped on reset so a world change cannot
// keep a pointer from a previous Level.
std::map<std::string, Block const*> gResolved;
std::uint64_t gBoundGeneration{};

Block const* resolveBlock(std::string const& name) {
    if (name.empty()) return nullptr;
    if (auto const found = gResolved.find(name); found != gResolved.end()) return found->second;
    auto const block = Block::tryGetFromRegistry(HashedString{name});
    auto const* value = block ? &*block : nullptr;
    // An air result is a valid "erase" target, but it is not a placeable block;
    // callers use eraseCell for that. Cache the raw result either way so a
    // repeated lookup does not hit the registry.
    gResolved.emplace(name, value);
    return value;
}

// Base lookup used for no-op detection: the published structure's own cell.
std::optional<EditBlockRef> baseLookupFor(
    std::shared_ptr<LoadedStructure const> const& base, Cell local
) {
    if (!base) return std::nullopt;
    auto const index = base->renderBlocks.find(
        static_cast<int>(local.x), static_cast<int>(local.y), static_cast<int>(local.z));
    if (!index) return EditBlockRef{};
    return static_cast<EditBlockRef>(base->renderBlocks[*index].block);
}

std::shared_ptr<LoadedStructure const> loadedStructure() {
    return detail::StructureSession::getInstance().loaded();
}

} // namespace

bool bindToLoaded() {
    std::lock_guard lock(gMutex);
    auto const loaded = loadedStructure();
    if (!loaded) {
        gModel.reset();
        gResolved.clear();
        gBoundGeneration = 0;
        return false;
    }
    if (gModel.bound() && gModel.generation() == loaded->generation) return true;
    gModel.bind(loaded->generation, Cell{loaded->sizeX, loaded->sizeY, loaded->sizeZ});
    gResolved.clear();
    gBoundGeneration = loaded->generation;
    return true;
}

void reset() {
    std::lock_guard lock(gMutex);
    gModel.reset();
    gResolved.clear();
    gBoundGeneration = 0;
}

bool available() {
    std::lock_guard lock(gMutex);
    return gModel.bound();
}
std::uint64_t generation() {
    std::lock_guard lock(gMutex);
    return gModel.generation();
}
std::size_t editCount() {
    std::lock_guard lock(gMutex);
    return gModel.editCount();
}
bool canUndo() {
    std::lock_guard lock(gMutex);
    return gModel.canUndo();
}
bool canRedo() {
    std::lock_guard lock(gMutex);
    return gModel.canRedo();
}
std::optional<std::string> nextUndoLabel() {
    std::lock_guard lock(gMutex);
    auto const* label = gModel.nextUndoLabel();
    return label ? std::optional<std::string>{*label} : std::nullopt;
}
std::optional<std::string> nextRedoLabel() {
    std::lock_guard lock(gMutex);
    auto const* label = gModel.nextRedoLabel();
    return label ? std::optional<std::string>{*label} : std::nullopt;
}

bool setCell(Cell local, std::string const& blockName) {
    std::lock_guard lock(gMutex);
    if (!gModel.bound()) return false;
    auto const* block = resolveBlock(blockName);
    if (!block) return false;
    auto const base = loadedStructure();
    return gModel.setCell(local, static_cast<EditBlockRef>(block), blockName,
        [&](Cell cell) { return baseLookupFor(base, cell); });
}

bool eraseCell(Cell local) {
    std::lock_guard lock(gMutex);
    if (!gModel.bound()) return false;
    auto const base = loadedStructure();
    return gModel.eraseCell(local, "erase",
        [&](Cell cell) { return baseLookupFor(base, cell); });
}

bool fillBox(Cell minimum, Cell maximumExclusive, std::string const& blockName) {
    std::lock_guard lock(gMutex);
    if (!gModel.bound()) return false;
    auto const* block = resolveBlock(blockName);
    if (!block) return false;
    auto const base = loadedStructure();
    return gModel.fillBox(minimum, maximumExclusive, static_cast<EditBlockRef>(block), blockName,
        [&](Cell cell) { return baseLookupFor(base, cell); });
}

bool replaceAll(std::string const& fromBlockName, std::string const& toBlockName) {
    std::lock_guard lock(gMutex);
    if (!gModel.bound()) return false;
    auto const* from = resolveBlock(fromBlockName);
    auto const* to = resolveBlock(toBlockName);
    if (!from || !to) return false;
    auto const base = loadedStructure();
    return gModel.replaceWhere(
        [from](Cell, EditBlockRef value) { return value == static_cast<EditBlockRef>(from); },
        static_cast<EditBlockRef>(to), fromBlockName + " -> " + toBlockName,
        [&](Cell cell) { return baseLookupFor(base, cell); });
}

bool applySelection(std::vector<Cell> const& cells, std::string const& blockName) {
    std::lock_guard lock(gMutex);
    if (!gModel.bound()) return false;
    auto const* block = resolveBlock(blockName);
    if (!block) return false;
    auto const base = loadedStructure();
    return gModel.applySelection(cells, static_cast<EditBlockRef>(block), blockName,
        [&](Cell cell) { return baseLookupFor(base, cell); });
}

std::optional<std::vector<Cell>> connectedRegion(Cell start, std::string const& blockName) {
    std::lock_guard lock(gMutex);
    if (!gModel.bound()) return std::nullopt;
    auto const* block = resolveBlock(blockName);
    if (!block) return std::nullopt;
    auto const base = loadedStructure();
    auto const target = static_cast<EditBlockRef>(block);
    return gModel.connectedRegion(start, [&](Cell cell, EditBlockRef value) {
        // The overlay wins; otherwise compare against the published structure.
        if (gModel.isEdited(cell)) return value == target;
        auto const baseValue = baseLookupFor(base, cell);
        return baseValue && *baseValue == target;
    });
}

bool undo() {
    std::lock_guard lock(gMutex);
    return gModel.undo();
}
bool redo() {
    std::lock_guard lock(gMutex);
    return gModel.redo();
}

bool commit() {
    std::lock_guard lock(gMutex);
    if (!gModel.bound() || !gModel.dirty()) return false;
    auto const base = loadedStructure();
    if (!base || base->generation != gModel.generation()) return false;

    // Applying an edit republishes the blueprint as a new generation, which the
    // renderer treats as a fresh activation. Reuse the anchor of the projection
    // that is active RIGHT NOW, proven to belong to the generation being
    // edited. Falling back to the player's feet here is what made Apply
    // teleport the projection; a saved anchor for the same path is not proof
    // (it can belong to an older generation, placement or world).
    auto const live = projection::currentStructureAnchor();
    auto const anchor = reusableEditAnchor(
        live ? std::optional<std::array<int, 3>>{std::array<int, 3>{live->x, live->y, live->z}}
             : std::nullopt,
        live ? live->structureGeneration : 0,
        base->generation);
    if (!anchor) return false;

    auto const nextGeneration = detail::nextStructureGeneration();
    auto const resolve = [&](Cell local) -> std::optional<StructureBlock> {
        auto const value = gModel.edited(local);
        if (!value || *value == nullptr) return std::nullopt;
        auto const* block = static_cast<Block const*>(*value);
        StructureBlock cell;
        cell.x = static_cast<int>(local.x);
        cell.y = static_cast<int>(local.y);
        cell.z = static_cast<int>(local.z);
        cell.block = block;
        // A waterlogged body keeps its liquid layer only when the replacement is
        // itself the same block; a different block starts dry. The native
        // placement path decides the real liquid state, so do not invent one.
        cell.liquid = nullptr;
        return cell;
    };
    auto applied = applyProjectionEdits(base, gModel, resolve, nextGeneration);
    if (!applied.structure || applied.structure == base) return false;

    // Material indices are derived from the cell set, so they must be recomputed
    // before publication. This is the same helper the loaders use.
    auto edited = std::const_pointer_cast<LoadedStructure>(applied.structure);
    detail::assignMaterialIndices(*edited);
    edited->materialCount = 0;
    for (auto const& entry : edited->renderBlocks) {
        edited->materialCount = std::max<std::uint64_t>(
            edited->materialCount,
            static_cast<std::uint64_t>(std::max(entry.materialIndex, entry.liquidMaterialIndex) + 1));
    }

    // Publish through the existing session so every consumer sees one truth.
    auto& session = detail::StructureSession::getInstance();
    auto const snapshot = session.snapshot();
    // Hand the proven anchor to the renderer BEFORE the new generation becomes
    // visible. enableStructureProjection() consumes it, so the rebuilt
    // projection keeps its placement instead of choosing the player's feet.
    // The transform, layer, visibility, dimension and request stamp are already
    // preserved by replaceLoaded(); only the anchor needs an explicit request.
    projection::requestNextStructureAnchor((*anchor)[0], (*anchor)[1], (*anchor)[2]);
    session.replaceLoaded(edited, snapshot.lastPath, i18n::Message{i18n::TextKey::StatusProjectionEdited},
        snapshot.request);
    gModel.clearEdits();
    gModel.bind(edited->generation, Cell{edited->sizeX, edited->sizeY, edited->sizeZ});
    gBoundGeneration = edited->generation;
    return true;
}

} // namespace lholo::structure::edit
