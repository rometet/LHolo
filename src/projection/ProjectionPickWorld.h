// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Strongly-owned snapshot of the projection's virtual world for one native
// Pick Block call. The projection replaces its immutable lookup when a layer or
// structure changes; holding these shared_ptrs keeps both the lookup and every
// Block pointer returned from it alive until the native call returns.

#pragma once

#include "projection/world/ProjectionVirtualWorld.h"

#include <functional>
#include <memory>
#include <optional>

class BlockSource;
class LocalPlayer;

namespace lholo::projection {

struct ProjectionPickWorld {
    std::shared_ptr<detail::ProjectionWorldLookup const> lookup;
    std::shared_ptr<detail::ExpectedBlockActorMap>       actors;
    // The local player's current dimension region. The virtual view is pinned
    // to this exact BlockSource for the duration of the native call.
    BlockSource*                                          region{};
};

// Captures the current visible projection view for the player, or nullopt when
// no visible/current projection exists at this instant. Lock order and world
// lifecycle gates match queryProjection.
[[nodiscard]] std::optional<ProjectionPickWorld> captureProjectionPickWorld(
    LocalPlayer& player
);

// Runs `action` on this thread with the captured virtual world answering
// BlockSource reads for the pinned region. Returns false without running the
// action when the block-query hooks are not installed.
bool withProjectionPickWorld(
    ProjectionPickWorld const& world,
    std::function<void()> const& action
);

} // namespace lholo::projection
