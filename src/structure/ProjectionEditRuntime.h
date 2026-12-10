// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Native glue for projection editing (LH-03 / LH-04 / LH-05).
//
// Responsibilities kept deliberately narrow:
//   * own the single active ProjectionEditModel, bound to the loaded structure
//     generation so a stale overlay can never be applied to another blueprint;
//   * resolve an edited local cell to a real `StructureBlock` through the
//     Bedrock block registry (the only place that touches game objects);
//   * republish the edited structure through the existing StructureSession so
//     the renderer, verifier, materials and Easy Place all see one truth.
//
// Everything else (bounds, budgets, undo/redo, connected selection) lives in
// the engine-free ProjectionEditModel and is unit tested without Minecraft.
//
// Threading: every entry point here runs on the game tick / Present control
// plane, exactly like the existing structure load and region filter paths. No
// native pointer is retained across a world change: reset() drops the model and
// the resolver cache.

#pragma once

#include "structure/ProjectionEditModel.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class Block;

namespace lholo::structure::edit {

// Binds the edit model to the currently loaded structure. Called after a
// successful load/activation and after a world reset. Returns false when there
// is no loaded structure to edit.
bool bindToLoaded();

// Drops the model, history and resolver cache. Safe to call at any time.
void reset();

[[nodiscard]] bool available();
[[nodiscard]] std::uint64_t generation();
[[nodiscard]] std::size_t editCount();
[[nodiscard]] bool canUndo();
[[nodiscard]] bool canRedo();
[[nodiscard]] std::optional<std::string> nextUndoLabel();
[[nodiscard]] std::optional<std::string> nextRedoLabel();

// Resolves a Bedrock block by type name (and optional serialized states) and
// records the edit. `blockName` must be a namespaced vanilla/custom block id;
// an unknown name is refused rather than silently ignored.
bool setCell(Cell local, std::string const& blockName);
bool eraseCell(Cell local);
bool fillBox(Cell minimum, Cell maximumExclusive, std::string const& blockName);
bool replaceAll(std::string const& fromBlockName, std::string const& toBlockName);
bool applySelection(std::vector<Cell> const& cells, std::string const& blockName);

// Face-connected selection of cells whose effective block matches `blockName`.
[[nodiscard]] std::optional<std::vector<Cell>> connectedRegion(
    Cell start, std::string const& blockName
);

bool undo();
bool redo();

// Publishes the overlay as a new structure generation. Returns false when there
// is nothing to apply or the publication was refused. On success the model is
// cleared, because its edits are now part of the published structure.
bool commit();

} // namespace lholo::structure::edit
