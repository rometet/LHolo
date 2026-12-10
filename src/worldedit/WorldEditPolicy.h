// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Authorization and admission policy for world editing (LH-06).
//
// World editing rewrites real blocks, so every operation passes through this
// policy BEFORE any world state is touched. The policy is engine-free and
// exhaustively unit tested, because "the permission check is somewhere in the
// command handler" is exactly the kind of assumption that turns into a griefing
// bug.
//
// Rules fixed here:
//   * editing is OFF unless the server administrator explicitly enabled it;
//   * a caller must hold an editing role (Member or Admin) AND, when the
//     configuration requires it, be a server operator;
//   * a caller may only edit inside the configured world bounds, so a typo in a
//     coordinate cannot rewrite an unrelated base thousands of blocks away;
//   * a single operation is bounded by a cell budget and by a box extent, so a
//     huge selection is refused rather than attempted and half-applied;
//   * a caller may only touch regions it owns unless it is an admin, which is
//     what stops one player from overwriting another player's build;
//   * every refusal carries a distinct reason so the UI can explain it instead
//     of showing a generic failure.

#pragma once

#include "worldedit/WorldEditTypes.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lholo::worldedit {

enum class EditRole : std::uint8_t {
    Viewer = 0,
    Member = 1,
    Admin  = 2,
};

[[nodiscard]] constexpr bool mayEdit(EditRole role) noexcept {
    return role == EditRole::Member || role == EditRole::Admin;
}

// Why an operation was refused. Each value maps to its own user-facing message;
// collapsing them into one "denied" would hide the difference between "you are
// not allowed" and "that selection is too large".
enum class EditRefusal : std::uint8_t {
    None = 0,
    Disabled,          // world editing is not enabled on this server
    NotPermitted,      // the caller's role may not edit
    OperatorRequired,  // the configuration requires operator status
    OutsideWorldBounds,// the box leaves the configured editable area
    EmptySelection,    // the box has no cells
    TooManyCells,      // the box exceeds the per-operation cell budget
    TooWide,           // one axis exceeds the per-operation extent budget
    NotOwner,          // the caller does not own the target region
    Busy,              // another operation is already running
    InvalidPattern,    // the replacement block/pattern could not be resolved
};

[[nodiscard]] constexpr char const* editRefusalName(EditRefusal value) noexcept {
    switch (value) {
    case EditRefusal::None:              return "none";
    case EditRefusal::Disabled:          return "disabled";
    case EditRefusal::NotPermitted:      return "not-permitted";
    case EditRefusal::OperatorRequired:  return "operator-required";
    case EditRefusal::OutsideWorldBounds:return "outside-world-bounds";
    case EditRefusal::EmptySelection:    return "empty-selection";
    case EditRefusal::TooManyCells:      return "too-many-cells";
    case EditRefusal::TooWide:           return "too-wide";
    case EditRefusal::NotOwner:          return "not-owner";
    case EditRefusal::Busy:              return "busy";
    case EditRefusal::InvalidPattern:    return "invalid-pattern";
    }
    return "unknown";
}

// Administrator-controlled limits. Defaults are deliberately conservative:
// a fresh install must not be able to rewrite a million blocks in one command.
struct EditLimits {
    bool          enabled{false};
    bool          requireOperator{true};
    // Per-operation cell budget. 262144 = 64^3, the same order as the
    // projection edit overlay budget, so the two features stay comparable.
    std::uint64_t maxCells{262144};
    // Per-axis extent budget. A 1x1x1000000 selection is refused even though
    // its volume is small, because it would touch a million chunks in a line.
    int           maxExtent{512};
    // Editable world bounds, inclusive min / exclusive max. Absent means "no
    // additional bound", which is only safe because the cell budget still
    // applies; an administrator who wants a hard fence sets it.
    std::optional<RegionBox> worldBounds;
};

struct EditRequest {
    EditRole                 role{EditRole::Viewer};
    bool                     isOperator{};
    RegionBox                box{};
    // Ownership check: the caller's own key and the key that owns the region.
    // An empty target owner means "unowned", which any editor may modify.
    std::string              actorKey;
    std::string              targetOwnerKey;
    bool                     operationRunning{};
    bool                     patternResolved{true};
};

// The single admission decision. Returns EditRefusal::None when the operation
// may proceed. Order matters: the cheapest and most fundamental checks run
// first so a disabled server never even evaluates ownership.
[[nodiscard]] inline EditRefusal admitEdit(EditLimits const& limits, EditRequest const& request) noexcept {
    if (!limits.enabled) return EditRefusal::Disabled;
    if (!mayEdit(request.role)) return EditRefusal::NotPermitted;
    if (limits.requireOperator && !request.isOperator) return EditRefusal::OperatorRequired;
    if (request.operationRunning) return EditRefusal::Busy;
    if (!request.patternResolved) return EditRefusal::InvalidPattern;
    if (!request.box.valid()) return EditRefusal::EmptySelection;

    auto const extentX = request.box.max.x - request.box.min.x;
    auto const extentY = request.box.max.y - request.box.min.y;
    auto const extentZ = request.box.max.z - request.box.min.z;
    if (limits.maxExtent > 0
        && (extentX > limits.maxExtent || extentY > limits.maxExtent || extentZ > limits.maxExtent))
        return EditRefusal::TooWide;

    auto const volume = request.box.volume();
    if (limits.maxCells > 0 && volume > limits.maxCells) return EditRefusal::TooManyCells;

    if (limits.worldBounds) {
        auto const& bounds = *limits.worldBounds;
        if (request.box.min.x < bounds.min.x || request.box.min.y < bounds.min.y
            || request.box.min.z < bounds.min.z || request.box.max.x > bounds.max.x
            || request.box.max.y > bounds.max.y || request.box.max.z > bounds.max.z)
            return EditRefusal::OutsideWorldBounds;
    }

    // Ownership is checked last: it is the only rule that needs a string
    // comparison, and an admin bypasses it entirely.
    if (request.role != EditRole::Admin && !request.targetOwnerKey.empty()
        && request.targetOwnerKey != request.actorKey)
        return EditRefusal::NotOwner;

    return EditRefusal::None;
}

// Splits a box into chunk-aligned sub-boxes so a large operation can be applied
// incrementally with progress and cancellation between batches. The split is
// exact: the union of the returned boxes is the input box, with no overlap and
// no gap. An invalid box yields no boxes.
[[nodiscard]] inline std::vector<RegionBox> splitByChunk(RegionBox const& box, int chunkSize = 16) {
    std::vector<RegionBox> result;
    if (!box.valid() || chunkSize <= 0) return result;
    // Floor division so negative coordinates align to the same chunk grid the
    // game uses; truncation toward zero would merge the -1 and 0 chunks.
    auto const floorDiv = [](int value, int divisor) {
        auto quotient = value / divisor;
        if ((value % divisor != 0) && ((value < 0) != (divisor < 0))) --quotient;
        return quotient;
    };
    auto const chunkMin = [&](int value) { return floorDiv(value, chunkSize) * chunkSize; };

    for (int x = chunkMin(box.min.x); x < box.max.x; x += chunkSize) {
        auto const x0 = std::max(x, box.min.x);
        auto const x1 = std::min(x + chunkSize, box.max.x);
        if (x1 <= x0) continue;
        for (int y = chunkMin(box.min.y); y < box.max.y; y += chunkSize) {
            auto const y0 = std::max(y, box.min.y);
            auto const y1 = std::min(y + chunkSize, box.max.y);
            if (y1 <= y0) continue;
            for (int z = chunkMin(box.min.z); z < box.max.z; z += chunkSize) {
                auto const z0 = std::max(z, box.min.z);
                auto const z1 = std::min(z + chunkSize, box.max.z);
                if (z1 <= z0) continue;
                result.push_back({{x0, y0, z0}, {x1, y1, z1}});
            }
        }
    }
    return result;
}

} // namespace lholo::worldedit
