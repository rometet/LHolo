// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

#include "projection/world/ProjectionVirtualWorld.h"
#include "projection/world/ProjectionVirtualAirPolicy.h"

#include <atomic>
#include <tuple>
#include <utility>

#include "mc/world/level/BlockPos.h"

namespace lholo::projection::detail {
namespace {

thread_local ProjectionWorldLookup const* gTessellationLookup{};
thread_local ExpectedBlockActorMap const* gTessellationBlockActors{};
thread_local NativeLiquidTelemetry*       gNativeLiquidTelemetry{};
thread_local BlockSource const*           gTessellationExpectedRegion{};
thread_local bool                         gSuppressRegionWrites{};
thread_local Block const*                 gDiodeAir{};
thread_local int                          gDiodeCenterX{}, gDiodeCenterY{}, gDiodeCenterZ{};
std::atomic_uint64_t                      gTessellationSubstitutions{};

// A scope without an expected region keeps the historical rendering behaviour.
// A pick scope pins one exact BlockSource, so a different level/region on the
// same thread (including a synchronously dispatched server-side query) must
// fall through to the real world.
bool regionMatches(BlockSource const* region) noexcept {
    return !gTessellationExpectedRegion || region == gTessellationExpectedRegion;
}

Block const* substitute(Block const* block) noexcept {
    if (block && gTessellationExpectedRegion) {
        gTessellationSubstitutions.fetch_add(1, std::memory_order_relaxed);
    }
    return block;
}

} // namespace

ScopedRegionWriteSuppression::ScopedRegionWriteSuppression()
: mPrevious(std::exchange(gSuppressRegionWrites, true)) {}

ScopedRegionWriteSuppression::~ScopedRegionWriteSuppression() {
    gSuppressRegionWrites = mPrevious;
}

bool regionWritesSuppressed() {
    return gSuppressRegionWrites;
}

ScopedTessellationBlocks::ScopedTessellationBlocks(
    ProjectionWorldLookup const& worldLookup,
    ExpectedBlockActorMap const& blockActors,
    NativeLiquidTelemetry*       telemetry,
    BlockSource const*           expectedRegion
)
: mPreviousLookup(std::exchange(gTessellationLookup, &worldLookup)),
  mPreviousBlockActors(std::exchange(gTessellationBlockActors, &blockActors)),
  mPreviousTelemetry(std::exchange(gNativeLiquidTelemetry, telemetry)),
  mPreviousExpectedRegion(std::exchange(gTessellationExpectedRegion, expectedRegion)) {}

ScopedTessellationBlocks::~ScopedTessellationBlocks() {
    // Restore every thread-local slot, including the region pin, so a nested
    // rendering scope keeps its own (usually null) view.
    gTessellationExpectedRegion = mPreviousExpectedRegion;
    gTessellationLookup      = mPreviousLookup;
    gTessellationBlockActors = mPreviousBlockActors;
    gNativeLiquidTelemetry   = mPreviousTelemetry;
}

ScopedDiodeAirNeighborhood::ScopedDiodeAirNeighborhood(
    BlockPos const& center, Block const* air
) noexcept
: mPreviousAir(std::exchange(gDiodeAir, air)),
  mPreviousX(std::exchange(gDiodeCenterX, center.x)),
  mPreviousY(std::exchange(gDiodeCenterY, center.y)),
  mPreviousZ(std::exchange(gDiodeCenterZ, center.z)) {}

ScopedDiodeAirNeighborhood::~ScopedDiodeAirNeighborhood() noexcept {
    gDiodeAir = mPreviousAir;
    gDiodeCenterX = mPreviousX;
    gDiodeCenterY = mPreviousY;
    gDiodeCenterZ = mPreviousZ;
}

bool isDiodeVirtualAirPosition(BlockPos const& pos) noexcept {
    return gDiodeAir && inVirtualAirNeighborhood(
        pos.x, pos.y, pos.z,
        gDiodeCenterX, gDiodeCenterY, gDiodeCenterZ
    );
}

Block const* findTessellationBlock(BlockPos const& position, BlockSource const* region) {
    if (!gTessellationLookup || !regionMatches(region)) return nullptr;
    auto const* found = gTessellationLookup->blockAt(
        std::tuple{position.x, position.y, position.z}
    );
    if (found) return substitute(found);
    return isDiodeVirtualAirPosition(position) ? substitute(gDiodeAir) : nullptr;
}

Block const* findTessellationLiquid(BlockPos const& position, BlockSource const* region) {
    if (!gTessellationLookup || !regionMatches(region)) return nullptr;
    if (gNativeLiquidTelemetry) ++gNativeLiquidTelemetry->virtualLiquidQueryHits;
    auto const* found = gTessellationLookup->liquidAt(
        std::tuple{position.x, position.y, position.z}
    );
    if (found) return substitute(found);
    return isDiodeVirtualAirPosition(position) ? substitute(gDiodeAir) : nullptr;
}

BlockActor const* findTessellationBlockActor(BlockPos const& position, BlockSource const* region) {
    if (!gTessellationBlockActors || !regionMatches(region)) return nullptr;
    auto const found = gTessellationBlockActors->find(
        std::tuple{position.x, position.y, position.z}
    );
    if (found == gTessellationBlockActors->end()) return nullptr;
    if (gTessellationExpectedRegion) {
        gTessellationSubstitutions.fetch_add(1, std::memory_order_relaxed);
    }
    return found->second.get();
}

std::uint64_t tessellationSubstitutionCount() noexcept {
    return gTessellationSubstitutions.load(std::memory_order_relaxed);
}

} // namespace lholo::projection::detail
