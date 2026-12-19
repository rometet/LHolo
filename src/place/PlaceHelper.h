// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#pragma once

#include "place/PlacementModes.h"
#include "place/PlacementAvailabilityPolicy.h"

#include <optional>
#include <string>
#include <vector>

class Player;
class ItemStack;

namespace lholo::place {

bool isEnabled();
bool isRangeEnabled();
bool isManualMode();
// True only for the explicit high-speed Easy Place variant. isEnabled() is
// also true for ordinary Easy Place, so callers that must not enable a burst
// path use this predicate.
bool isEasyMultiMode();
void setPlacementRadius(int radius);
int  getPlacementRadius();
// Easy Place only: fill up to N vertical schematic cells below a visible,
// correctly placed top cell without changing the displayed layer (1 = off).
void setEasyPlaceColumnDepth(int depth);
int  getEasyPlaceColumnDepth();
// Max distinct Easy Place dispatches within one client game tick (1 = legacy).
void setEasyPlaceMaxPerTick(int count);
int  getEasyPlaceMaxPerTick();
void setAutoPlacementBreakCooldownSeconds(int seconds);
int  getAutoPlacementBreakCooldownSeconds();
PlacementModes getPlacementModes();
// Single effective mode (Off when every assisted route is disabled).
PlacementMode placementMode();
// Persisted user intent restored after a world transition.
PlacementMode desiredPlacementMode();
// Applies one exclusive mode and records it as the desired mode. Returns true
// only when the effective mode changed. This is the only production mutator
// for the selected route; the legacy per-flag setters were removed so runtime
// state and the persisted desired mode cannot drift apart.
bool setPlacementMode(PlacementMode mode);
// Toggle one route from its key: the active desired route turns Off, otherwise
// the target becomes the single desired route. Returns the new desired mode, or
// nullopt for an invalid/Off target or when neither desired nor effective mode changes.
// An unavailable route is remembered as desired while its effective mode stays Off.
[[nodiscard]] std::optional<PlacementMode> togglePlacementMode(PlacementMode target);
// Applies a menu snapshot. Returns false only for a stale revision; an
// accepted no-op returns true (the caller compares modes if it needs change).
bool applyPlacementModes(PlacementModes const& modes);
std::vector<std::string> getManualPlacementAllowedItems();
bool setManualPlacementAllowedItems(std::vector<std::string> const& items);
// Exact held inventory item, never the blueprint target or a different slot.
bool isManualPlacementItemAllowed(ItemStack const& item);
bool isManualPlacementHeldItemAllowed(Player& player);
// Display name of the projected blueprint block currently under the crosshair.
std::string getAimedProjectedBlockName();

// Clears actions and coordinate-keyed caches owned by the previous dimension
// while preserving the user's active assisted-placement mode and settings.
void resetDimensionSession();

// Clears state that belongs to the current world while preserving user
// configuration such as placement radius, cooldown and the selected mode.
// The desired mode is only re-applied by restoreDesiredPlacementMode() once the
// caller has finished the world transition.
void resetWorldSession();

// Re-applies the persisted desired mode after a world transition has cleared
// the previous world's transient placement state. Returns true only when the
// effective mode changed. Not called during module disable.
bool restoreDesiredPlacementMode();

bool installHook();
bool uninstallHook();
// True only when every hook the assisted-placement executor needs is installed.
// The UI uses this to separate a desired mode from its actual availability.
bool placementRuntimeReady();
// Hook availability is reported per route. Selecting an unavailable route keeps
// it as desired mode but leaves the effective mode Off.
PlacementStopReason placementRouteStopReason(PlacementRoute route);
PlacementStopReason placementRouteStopReasonForPlayer(PlacementRoute route,Player& player);
std::string placementStopReasonJa(PlacementMode mode);

} // namespace lholo::place
