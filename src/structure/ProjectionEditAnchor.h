// LHolo - placement-anchor reuse policy for projection edits (engine-free)
//
// Applying an edit republishes the blueprint as a new structure generation. The
// renderer treats that as a fresh activation and, when no anchor request is
// pending, falls back to the player's feet. That is correct for a normal load
// and wrong for an edit: the user expects the projection to stay where it is.
//
// The live renderer anchor is the only acceptable source. A saved/restored
// anchor for the same path is NOT: it may belong to an older generation, a
// different placement or a previous world. When the live anchor cannot be
// proven to belong to exactly the generation being edited, the edit is refused
// instead of silently teleporting the projection.

#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace lholo::structure::edit {

// Returns the anchor to reuse, or nullopt when the live projection is absent or
// belongs to another generation. Callers must refuse the edit on nullopt.
[[nodiscard]] inline std::optional<std::array<int, 3>> reusableEditAnchor(
    std::optional<std::array<int, 3>> const& liveAnchor,
    std::uint64_t                            liveGeneration,
    std::uint64_t                            expectedGeneration
) noexcept {
    if (!liveAnchor || expectedGeneration == 0) return std::nullopt;
    if (liveGeneration != expectedGeneration) return std::nullopt;
    return liveAnchor;
}

} // namespace lholo::structure::edit
