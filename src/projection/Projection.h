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

#include <functional>
#include <optional>
#include <vector>

#include "projection/ProjectionTypes.h"

class BlockPos;
class LocalPlayer;
class Vec3;

namespace lholo::projection {

bool installHook();
void uninstallHook();

void disable();
float getOpacity();
void setOpacity(float opacity);
float getCorrectionFillOpacity();
void setCorrectionFillOpacity(float opacity);
float getCorrectionOutlineOpacity();
void setCorrectionOutlineOpacity(float opacity);
float getComparisonStrength();
void setComparisonStrength(float strength);
float getCorrectionOutlineWidth();
void setCorrectionOutlineWidth(float width);
bool getStructureBoundsEnabled();
void setStructureBoundsEnabled(bool enabled);
bool getRegionBoundsEnabled();
void setRegionBoundsEnabled(bool enabled);
bool getCorrectionSeeThrough();
void setCorrectionSeeThrough(bool enabled);
bool getMissingSeeThrough();
void setMissingSeeThrough(bool enabled);
void requestNextStructureAnchor(int x, int y, int z);
void cancelNextStructureAnchorRequest();
// Anchor of the projection that is actually active right now, or nullopt when
// no projection is active. Value-only and lock-free: safe from the menu render
// path. A projection edit must reuse this anchor instead of falling back to the
// player's feet, and must refuse the edit when it is absent.
std::optional<LiveProjectionAnchor> currentStructureAnchor();
// Reports the sticky signal produced by the LevelListener when the active
// world is destroyed. It remains set until world-state cleanup detaches the
// listener, so both Present and the projection render path can observe it.
bool consumeWorldExitRequest();
bool isDimensionSuspended();
BuildProgress getBuildProgress();
// Lightweight version query followed by a conditional snapshot capture. This
// keeps ProjectionState and its lock private while avoiding a large byte-vector
// copy when the caller already holds the current version.
std::optional<MaterialProgressKey> getMaterialProgressKey();
std::optional<MaterialProgressSnapshot> captureMaterialProgress(
    MaterialProgressKey const& expected,
    std::optional<MaterialProgressKey> const& previous = std::nullopt
);
bool isLayerVisible(
    int layer,
    structure::LayerDisplayMode layerDisplayMode,
    int displayLayer,
    int materialIndex = -1,
    int secondaryMaterialIndex = -1,
    structure::LayerAxis layerAxis = structure::LayerAxis::Y
);
std::vector<BrokenProjectionCell> takeBrokenProjectionCells(LocalPlayer& player);

ProjectionQuery queryProjection(LocalPlayer& player, BlockPos const& worldPos);
// Creative pick only: a strongly-owned snapshot of the virtual world used by
// one native LocalPlayer::pickBlock call. The snapshot keeps the immutable
// lookup and every Block pointer alive, and pins substitution to the local
// player's BlockSource. Implemented in ProjectionPickWorld.h / Projection.cpp.
struct ProjectionPickWorld;
[[nodiscard]] std::optional<ProjectionPickWorld> captureProjectionPickWorld(
    LocalPlayer& player
);
bool withProjectionPickWorld(
    ProjectionPickWorld const& world,
    std::function<void()> const& action
);
// Easy Place only: when the comparison cache is behind the visible world,
// allow an expected schematic block whose actual world cell is already air.
// Never make a filled world cell a placement target.
ProjectionQuery queryPlacementProjection(LocalPlayer& player, BlockPos const& worldPos);
// Explicit Easy Place column mode only: read a structural block even when
// its Y layer is hidden. The actual world cell must be air before placement.
ProjectionQuery queryEasyPlaceColumnCell(LocalPlayer& player, BlockPos const& worldPos);

std::vector<RangeCandidate> queryMissingCellsInRange(LocalPlayer& player, Vec3 const& center, float radius);

} // namespace lholo::projection
