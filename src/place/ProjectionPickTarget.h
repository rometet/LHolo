// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// One visible projected ghost resolved from the ordinary crosshair ray. This is
// deliberately a single-cell result: the creative pick action never uses the
// floor band, a hidden column, range scanning or a recently-placed skip.

#pragma once

#include "mc/deps/core/math/Vec3.h"
#include "mc/world/level/BlockPos.h"

#include <optional>

class Block;
class LocalPlayer;

namespace lholo::place {

struct ProjectionPickTarget {
    BlockPos     cell{};
    unsigned char face{};
    Vec3         clickPos{};
    Block const* block{};
};

// Returns the first visible projected missing cell under the ordinary crosshair
// ray, capped by the player's native pick range. A real block in front, an
// entity closer than the ghost, an occluded cell and the camera's own cell are
// not valid targets. Nullopt means "preserve vanilla input".
[[nodiscard]] std::optional<ProjectionPickTarget> visibleProjectionPickTarget(
    LocalPlayer& player
);

} // namespace lholo::place
