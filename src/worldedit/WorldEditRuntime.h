// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Native world-edit adapter (LH-06).
//
// This is the ONLY translation unit in the world-edit feature that touches
// Minecraft. Everything above it (policy, queue, journal, batching) is
// engine-free and unit tested; this file converts those values to `BlockPos` /
// `Block const*` and performs the actual writes.
//
// Safety rules enforced here, not in the caller:
//   * every write goes through the same admission policy, re-checked at the
//     moment of execution so a permission change between planning and running
//     cannot be bypassed;
//   * a batch is applied cell by cell, and every cell that was changed is
//     recorded with its previous state BEFORE the write, so a rollback can
//     restore it;
//   * a cell whose chunk is not fully loaded is skipped and reported, never
//     force-loaded: loading chunks as a side effect of an edit would change the
//     world beyond what the caller asked for;
//   * block entities are captured and restored, because a chest that loses its
//     contents to a fill is data loss, not a cosmetic difference;
//   * the world is only touched on the owning thread. A batch executed from
//     another thread is refused rather than corrupting the chunk cache.
//
// Threading: `tick()` runs on the server/game thread. The queue is stepped one
// batch per tick so a large operation cannot stall the server.

#pragma once

#include "worldedit/WorldEditPolicy.h"
#include "worldedit/WorldEditPaste.h"
#include "worldedit/WorldEditQueue.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lholo::worldedit {

// Which dimension an operation targets. Kept as a plain value so the caller
// does not have to hold a native pointer across frames.
struct EditTarget {
    int dimensionId{};
};

// Installs the native executor and starts draining the queue from the game
// tick. Returns false when the world is not available yet.
bool install();
void uninstall();

// Called once per server/game tick. Applies at most one batch.
void tick();

// Plans a fill of `box` with `blockName`. The block name is resolved through
// the registry; an unknown name is refused with InvalidPattern rather than
// silently writing air.
EditRefusal beginFill(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    std::string const& blockName
);

// Plans a replace of every cell in `box` whose current block matches
// `fromBlockName` with `toBlockName`.
EditRefusal beginReplace(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    std::string const& fromBlockName,
    std::string const& toBlockName
);

// Plans clearing `box` to air.
EditRefusal beginDelete(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target
);

// Plans a paste of a captured source volume (LH-07). `sourceCells` carry the
// source-local coordinate AND the block identity to write there, so a paste is
// a real copy of the captured cells rather than a uniform fill. `size` is the
// source extent; rotation/mirror follow the projection transform. The
// destination box is derived from the transformed extent, so the admission
// policy sees the real footprint.
EditRefusal beginPaste(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    std::vector<PasteCell> const& sourceCells,
    BlockPos3 size,
    int quarterTurns,
    int mirror,
    BlockPos3 origin
);

// Plans a grid paste: `counts` copies of the captured source, spaced by
// `spacing`. The whole grid is ONE queue operation, so a refused copy cannot
// leave a partial grid behind. The spacing must be at least the transformed
// extent on each axis and the total is bounded; both are refused, not clamped.
EditRefusal beginGridPaste(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    std::vector<PasteCell> const& sourceCells,
    BlockPos3 size,
    int quarterTurns,
    int mirror,
    BlockPos3 origin,
    BlockPos3 spacing,
    BlockPos3 counts
);

// Plans a clone of `source` into `destination` (LH-09). The source is read from
// the world at execution time, so a clone always copies what is actually there.
// An overlapping destination is refused: a clone that overwrote its own source
// would produce a result the user cannot predict.
EditRefusal beginClone(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    RegionBox source,
    BlockPos3 destinationOrigin
);

// Plans a move: clone to `destinationOrigin`, then clear the source. Refused
// when the destination overlaps the source.
EditRefusal beginMove(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    RegionBox source,
    BlockPos3 destinationOrigin
);

void cancel();
[[nodiscard]] EditProgress progress();
[[nodiscard]] bool canUndo();
// Undoes the newest journal entry. Returns false when there is nothing to undo
// or the world could not be restored.
bool undoLast();

// Drops the plan, the journal and the resolved block cache. Called on world
// exit so a stale plan can never be applied to a different world.
void reset();

} // namespace lholo::worldedit
