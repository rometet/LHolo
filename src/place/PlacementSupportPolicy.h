#pragma once

#include <cstdint>
#include <string_view>

namespace lholo::place::detail {

// A real click support must not be consumed by vanilla BlockItem placement.
// Do not conflate interactable, non-full or waterlogged blocks with liquids.
// The block in the primary layer is authoritative for support classification.
template<class Region, class Pos, class Block>
[[nodiscard]] bool isValidPlacementSupport(
    Region const& region, Pos const& pos, Block const& placing
) {
    auto const& support = region.getBlock(pos);
    if (support.isAir() || support.getMaterial().mLiquid) return false;
    auto const& type = support.getBlockType();
    return type.mayPick(region, support, false)
        && !type.canBeBuiltOver(support, region, pos, placing.getBlockType());
}

// Bedrock's interaction predicate is the primary source. These vanilla
// families also have stateful use paths on versions where it is incomplete.
[[nodiscard]] constexpr bool knownInteractiveSupport(std::string_view name) noexcept {
    if (!name.starts_with("minecraft:")) return false;
    name.remove_prefix(10);
    // Iron variants are not opened by hand; trust the native predicate.
    if (name=="iron_door" || name=="iron_trapdoor") return false;
    return name=="trapdoor" || name.ends_with("_trapdoor")
        || name=="door" || name.ends_with("_door")
        || name=="fence_gate" || name.ends_with("_fence_gate")
        || name=="lever" || name.ends_with("_button")
        || name=="chest" || name=="trapped_chest" || name=="ender_chest"
        || name=="barrel" || name=="hopper" || name=="dispenser" || name=="dropper"
        || name=="crafter" || name=="furnace" || name=="lit_furnace"
        || name=="blast_furnace" || name=="lit_blast_furnace"
        || name=="smoker" || name=="lit_smoker"
        || name=="repeater" || name.ends_with("_repeater")
        || name=="comparator" || name.ends_with("_comparator")
        || name=="shulker_box" || name.ends_with("_shulker_box");
}

template<class Block>
[[nodiscard]] bool isInteractivePlacementSupport(Block const& block) {
    return block.getBlockType().isInteractiveBlock()
        || knownInteractiveSupport(block.getTypeName());
}

// Keep the explicit air-mPos path separate from real-support placement.
template<class Pos>
[[nodiscard]] constexpr bool placementSupportMapsToCell(
    Pos const& support, unsigned face, Pos const& cell
) noexcept {
    if (face >= 6) return false;
    return static_cast<std::int64_t>(support.x) + (face == 5 ? 1 : face == 4 ? -1 : 0) == cell.x
        && static_cast<std::int64_t>(support.y) + (face == 1 ? 1 : face == 0 ? -1 : 0) == cell.y
        && static_cast<std::int64_t>(support.z) + (face == 3 ? 1 : face == 2 ? -1 : 0) == cell.z;
}

template<class Region, class Pos, class Block>
[[nodiscard]] bool placementSupportStillValid(
    Region const& region, Pos const& support, unsigned face,
    Pos const& cell, Block const& placing
) {
    if (face >= 6) return false;
    if (support == cell) return region.getBlock(cell).isAir();
    return placementSupportMapsToCell(support, face, cell)
        && isValidPlacementSupport(region, support, placing);
}
} // namespace lholo::place::detail
