// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Thread-local virtual block view used only while LHolo tessellates or renders
// projected block entities. Outside an explicit scope every query is empty.
//
// Round 4 adds an optional expected BlockSource. The creative Pick Block scope
// pins the local player's region so the native call can never observe the
// projected ghost through an unrelated level/region on the same thread.

#pragma once

#include "projection/core/ProjectionInternalTypes.h"
#include "projection/world/ProjectionWorldLookup.h"

#include <cstdint>

class Block;
class BlockActor;
class BlockPos;
class BlockSource;

namespace lholo::projection::detail {

class ScopedTessellationBlocks {
public:
    explicit ScopedTessellationBlocks(
        ProjectionWorldLookup const& worldLookup,
        ExpectedBlockActorMap const&  blockActors,
        NativeLiquidTelemetry*       telemetry = nullptr,
        // Null keeps the rendering behaviour (any region on this thread).
        // Non-null restricts substitutions to exactly this BlockSource.
        BlockSource const*           expectedRegion = nullptr
    );
    ~ScopedTessellationBlocks();

    ScopedTessellationBlocks(ScopedTessellationBlocks const&) = delete;
    ScopedTessellationBlocks& operator=(ScopedTessellationBlocks const&) = delete;

private:
    ProjectionWorldLookup const* mPreviousLookup{};
    ExpectedBlockActorMap const* mPreviousBlockActors{};
    NativeLiquidTelemetry*       mPreviousTelemetry{};
    BlockSource const*           mPreviousExpectedRegion{};
};

// During a diode's native tessellation, unoccupied schematic neighbors are
// air, not whatever blocks happen to be in the player's real world.
// Scope is thread-local and restricted to a five-block neighborhood.
class ScopedDiodeAirNeighborhood {
public:
    ScopedDiodeAirNeighborhood(BlockPos const& center, Block const* air) noexcept;
    ~ScopedDiodeAirNeighborhood() noexcept;
    ScopedDiodeAirNeighborhood(ScopedDiodeAirNeighborhood const&) = delete;
    ScopedDiodeAirNeighborhood& operator=(ScopedDiodeAirNeighborhood const&) = delete;
private:
    Block const* mPreviousAir{};
    int mPreviousX{}, mPreviousY{}, mPreviousZ{};
};

[[nodiscard]] bool isDiodeVirtualAirPosition(BlockPos const& position) noexcept;

// Vanilla BlockType::connectionUpdate recomputes a block's flattened
// connection states correctly for every family (fences, glass panes, iron
// bars) but also applies its result to the region it is given. Scope the
// calls with this guard: the BlockSource setBlock hooks then swallow every
// write the update attempts on this thread and the world stays untouched.
class ScopedRegionWriteSuppression {
public:
    ScopedRegionWriteSuppression();
    ~ScopedRegionWriteSuppression();

    ScopedRegionWriteSuppression(ScopedRegionWriteSuppression const&) = delete;
    ScopedRegionWriteSuppression& operator=(ScopedRegionWriteSuppression const&) = delete;

private:
    bool mPrevious{};
};

bool regionWritesSuppressed();

// `region` is the BlockSource being queried (the hook passes `this`). A scope
// with an expected region only substitutes for that exact region.
Block const*      findTessellationBlock(BlockPos const& position, BlockSource const* region = nullptr);
Block const*      findTessellationLiquid(BlockPos const& position, BlockSource const* region = nullptr);
BlockActor const* findTessellationBlockActor(BlockPos const& position, BlockSource const* region = nullptr);

// Successful ghost substitutions on any thread. A native Pick Block call uses
// a before/after delta to prove the engine actually read the scoped ghost.
[[nodiscard]] std::uint64_t tessellationSubstitutionCount() noexcept;

} // namespace lholo::projection::detail
