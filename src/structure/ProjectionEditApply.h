// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Applies a ProjectionEditModel overlay to a published structure (LH-03).
//
// The published `LoadedStructure` is immutable and shared with the render
// thread, the verifier and Easy Place. Applying an edit therefore produces a
// NEW structure value; the base is never mutated. That keeps every existing
// consumer correct without teaching each of them about the overlay:
//
//   * the renderer rebuilds the affected sections from the new cell set,
//   * the material tracker recounts from the new cell set,
//   * the verifier compares the new expected cells,
//   * Easy Place targets the new expected cells.
//
// This translation unit is engine-free: `StructureBlock` holds only opaque
// `Block const*` identities, and the caller supplies the resolved replacement
// cell (native block pointer plus material indices). Nothing here dereferences
// a game object, so the merge is unit-testable without Minecraft.

#pragma once

#include "structure/ProjectionEditModel.h"
#include "structure/StructureLoader.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace lholo::structure {

// Resolves the replacement cell for an edited local coordinate. Returning
// nullopt means "this edit cannot be represented" (for example the caller could
// not resolve the native block); the cell is then left at its base value and
// the result reports `unresolved`.
using EditCellResolver = std::function<std::optional<StructureBlock>(Cell local)>;

struct ProjectionEditApplyResult {
    std::shared_ptr<LoadedStructure const> structure;
    std::size_t applied{};    // edits that changed a cell
    std::size_t erased{};     // edits that removed a cell
    std::size_t unresolved{}; // edits the resolver could not represent
    std::size_t skipped{};    // edits outside the structure bounds
};

// Builds a new structure with the overlay applied. The returned structure keeps
// the base's path, sizes, regions and source metadata, and gets a fresh
// generation so every generation-keyed consumer retires its cached state.
//
// `nextGeneration` must be non-zero and different from the base generation; the
// caller owns the global counter. When the overlay is empty or unbound the base
// is returned unchanged (no copy, no generation bump).
[[nodiscard]] ProjectionEditApplyResult applyProjectionEdits(
    std::shared_ptr<LoadedStructure const> const& base,
    ProjectionEditModel const&                    edits,
    EditCellResolver const&                       resolve,
    std::uint64_t                                 nextGeneration
);

} // namespace lholo::structure
