// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Shared, type-safe layer grouping and visibility modes. Persistent settings
// and Dear ImGui keep their stable integer representation only at the edges.

#pragma once

#include <algorithm>

namespace lholo::structure {

enum class LayerAxis : int {
    Y        = 0,
    X        = 1,
    Material = 2,
    // Appended; 0/1/2 retain their source-coordinate/Material meaning.
    BottomToTop = 3,
    TopToBottom = 4,
    WestToEast = 5,
    EastToWest = 6,
    NorthToSouth = 7,
    SouthToNorth = 8,
};

enum class LayerDisplayMode : int {
    All           = 0,
    Single        = 1,
    UpToCurrent   = 2,
    FromCurrent   = 3,
};

[[nodiscard]] constexpr int toInt(LayerAxis value) {
    return static_cast<int>(value);
}

[[nodiscard]] constexpr int toInt(LayerDisplayMode value) {
    return static_cast<int>(value);
}

[[nodiscard]] constexpr LayerAxis layerAxisFromInt(int value) {
    if (value >= 3 && value <= 8) return static_cast<LayerAxis>(value);
    return static_cast<LayerAxis>(std::clamp(value, 0, 2));
}

[[nodiscard]] constexpr LayerDisplayMode layerDisplayModeFromInt(int value) {
    return static_cast<LayerDisplayMode>(std::clamp(value, 0, 3));
}

} // namespace lholo::structure

namespace lholo::projection::detail {

inline bool isLayerVisible(
    int layer,
    structure::LayerDisplayMode layerDisplayMode,
    int displayLayer,
    int materialIndex,
    int secondaryMaterialIndex,
    structure::LayerAxis layerAxis
) {
    if (layerAxis == structure::LayerAxis::Material) {
        // Full material view is still a full projection view. Extra world
        // blocks have no schematic material index, but correction must not
        // disappear merely because the UI grouping is set to materials.
        if (layerDisplayMode == structure::LayerDisplayMode::All) return true;
        auto const materialVisible = [&](int index) {
            if (index < 0) return false;
            switch (layerDisplayMode) {
            case structure::LayerDisplayMode::Single: return index == displayLayer;
            case structure::LayerDisplayMode::UpToCurrent: return index <= displayLayer;
            case structure::LayerDisplayMode::FromCurrent: return index >= displayLayer;
            default: return true;
            }
        };
        return materialVisible(materialIndex) || materialVisible(secondaryMaterialIndex);
    }
    switch (layerDisplayMode) {
    case structure::LayerDisplayMode::Single: return layer == displayLayer;
    case structure::LayerDisplayMode::UpToCurrent: return layer <= displayLayer;
    case structure::LayerDisplayMode::FromCurrent: return layer >= displayLayer;
    default: return true;
    }
}

} // namespace lholo::projection::detail
