// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Placement planning and execution. The executor owns the easy/range tick
// logic; game hooks stay in PlaceHelper and only call the public entry points.

#pragma once

#include <cstdint>

#include "mc/deps/core/math/Vec3.h"

class LocalPlayer;
class Player;
class BlockPos;
class Block;
class ItemStack;

namespace lholo::place::detail {

struct PlacementContext {
    Vec3  eye;
    float reachSquared;
    std::int64_t eyeX;
    std::int64_t eyeY;
    std::int64_t eyeZ;
    int   viewX;
    int   viewY;
    int   viewZ;
};

void tickEasyPlace(LocalPlayer& player);
bool shouldSuppressRepeatedTrapdoorUse(Player& player, BlockPos const& pos, bool freshPress);
bool queuedPlacementPathVisible(LocalPlayer&, BlockPos const& cell, BlockPos const& support, Vec3 const& relative);
bool queuedPredictionMatches(LocalPlayer&, BlockPos const& cell, Block const& ghost, ItemStack const&,
    unsigned char face, Vec3 const& relative, float pitch, float yaw);
// True only when the exact adjacent projected cell owns this native use.
bool shouldSuppressInteractivePlacementUse(Player& player, BlockPos const& support, unsigned face);

// Post-origin InventorySlot/InventoryContent observation. Called only after the
// native handler returned and the slot image was applied. It never treats the
// packet as proof: the live inventory, the outstanding receipt, owner, mode,
// world and aim must still match before a coalesced continuation is requested.
// Value-only notification: foreign/reentrant callbacks coalesce without looking
// up a client or borrowing a Player. Live reads require the observed game thread.
void notifyInventorySlotApplied(int containerId, int slot) noexcept;

enum class ManualTargetStatus {
    None,
    MissingMaterial,
    Ready,
};

// Fresh synchronous raytrace used by manual-mode hooks. Target detection and
// inventory availability stay separate so a missing item is never reported as
// an aiming failure or handed back to vanilla use-item handling.
ManualTargetStatus manualTargetStatusUnderCrosshair(Player& localPlayer);

} // namespace lholo::place::detail
