// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Creative-only contextual Pick Block for projected ghosts. The window
// procedure only records one physical middle-button edge; the LocalPlayer
// simulation tick re-validates it and then invokes the game's own
// LocalPlayer::pickBlock while the active projection answers the local
// BlockSource queries. The game itself resolves the ghost's real item and
// prefers an existing hotbar/backpack stack. When the resolved item is absent
// from the whole inventory and the player is genuinely Creative, LHolo uses the
// game's documented give-and-refresh path (Player::addAndRefresh: native
// Player::add plus native Player::sendInventory(true) through
// Mob::refreshInventory), then verifies the actual inventory/selection before
// reporting success. This is the ordinary creative full-inventory sync, not a
// handcrafted packet, a forged authority or a local-only stack.
//
// Round 4 removed the round-3 direct native call from the window procedure: the
// window thread is not proven to own the game simulation, HitResult/world
// pointers can change between message dispatch and a tick, and an access
// violation is not catchable. The real middle-button message is never consumed,
// so every ineligible press remains the ordinary vanilla middle-click.

#pragma once

#include <cstdint>

class LocalPlayer;
class HitResult;

namespace lholo::place {

// Called for one WM_MBUTTONDOWN/WM_MBUTTONDBLCLK edge from the window
// procedure. Performs only cheap read-only gating and stores at most one
// request; it never dereferences a world, player or HitResult and never enters
// native engine code. Returns true when a request was recorded (informational;
// the caller must still forward the real message to vanilla).
[[nodiscard]] bool requestCreativeProjectionPickBlock(
    std::uintptr_t gameWindow,
    bool foregroundGameWindow
);

// Called from the LocalPlayer tick callback (the proven game simulation
// context). Re-validates the recorded request against the same window, session,
// creative/local-player state and the visible crosshair ghost, then performs at
// most one native LocalPlayer::pickBlock for that request. A rejected request
// is dropped; vanilla already received the original middle button.
void tickDeferredProjectionPickBlock(LocalPlayer& player);

// The vanilla native input still receives the middle-click. Suppress only
// its pick on a real block behind the visible projected target. The deferred
// LHolo-owned native call is explicitly exempt from this check.
[[nodiscard]] bool suppressVanillaProjectionPick(LocalPlayer& player, HitResult const& hit);

// Clears any pending request without retiring the session. Used on focus loss
// and when the overlay tears down.
void cancelPendingProjectionPickBlock();

// Retires the request and advances the session epoch. Called on world and
// dimension transitions so a press cannot cross into a different world.
void resetProjectionPickSession();

// Full module-lifecycle teardown (hooks disabled/unloaded).
void uninstallProjectionPickSession();

} // namespace lholo::place
