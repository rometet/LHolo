// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

#include "projection/core/ProjectionRules.h"
#include "structure/NativeBlockTransform.h"
#include "projection/correction/StairShapeComparison.h"
#include "mc/world/level/block/states/BuiltInBlockStates.h"
#include <vector>

#include <array>
#include <string>
#include <type_traits>

#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/nbt/Tag.h"
#include "mc/world/Facing.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/NeighborBlockDirections.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/level/block/NeighborDirection.h"
#include "mc/world/level/block/VanillaStates.h"
#include "mc/world/level/block/actor/BlockActorType.h"
#include "mc/world/level/block/components/BlockConnectionComponent.h"
#include "mc/world/level/block/states/VanillaBlockStateTransformUtils.h"
#include "mc/world/level/levelgen/structure/LegacyStructureSettings.h"

#include "projection/world/ProjectionVirtualWorld.h"

namespace lholo::projection::detail {
namespace {

CompoundTag const* serializedBlockStates(Block const& block) {
    for (auto const& [key, value] : block.mSerializationId.get()) {
        if (key == "states" && value.hold<CompoundTag>()) return &value.get<CompoundTag>();
    }
    return nullptr;
}

bool serializedHorizontalDirectionMatches(Block const& expected, Block const& actual) {
    auto const* expectedStates = serializedBlockStates(expected);
    auto const* actualStates = serializedBlockStates(actual);
    if (!expectedStates || !actualStates) return false;
    for (auto const* key : {"minecraft:cardinal_direction", "direction"}) {
        auto const found = expectedStates->mTags.find(key);
        if (found == expectedStates->mTags.end()) continue;
        auto const actualFound = actualStates->mTags.find(key);
        return actualFound != actualStates->mTags.end()
            && found->second == actualFound->second;
    }
    return false;
}

bool serializedStatesMatchExcept(
    Block const& expected,
    Block const& actual,
    std::string_view ignoredState
) {
    auto const* expectedStates = serializedBlockStates(expected);
    auto const* actualStates = serializedBlockStates(actual);
    if (!expectedStates || !actualStates) return expectedStates == actualStates;

    std::size_t comparedExpected{};
    std::size_t comparedActual{};
    for (auto const& [key, value] : *expectedStates) {
        if (key == ignoredState) continue;
        ++comparedExpected;
        auto const found = actualStates->mTags.find(key);
        if (found == actualStates->mTags.end() || !(value == found->second)) return false;
    }
    for (auto const& [key, value] : *actualStates) {
        (void)value;
        if (key != ignoredState) ++comparedActual;
    }
    return comparedExpected == comparedActual;
}

} // namespace

Block const* transformExpectedBlock(
    Block const*                   block,
    LegacyStructureSettings const& settings,
    bool                           identityTransform
) {
    return transformExpectedBlock(block,settings.mRotation,settings.mMirror,identityTransform);
}

Block const* transformExpectedBlock(Block const* block, Rotation rotation, Mirror mirror, bool identityTransform) {
    // Use Bedrock's current generic state transformer. The legacy structure
    // aux-data mapper does not cover every modern state (notably
    // rail_direction), while this path owns the complete rotation/mirror
    // handling used by current blocks.
    return structure::nativeBlockTransform(block,identityTransform,rotation,mirror,
        [](Block const& value, Rotation turn, Mirror flip) {
            return VanillaBlockStateTransformUtils::transformBlock(value,turn,flip);
        });
}

Block const& withFlattenedConnections(
    Block const& block, BlockSource& region, BlockPos const& position
) {
    // Bedrock client 26.60 exposes the block connection component, rather than
    // the server-only BlockType::connectionUpdate entry point. This preserves
    // native neighbor-dependent stairs, fences, panes and bars.
    auto const* connections = block.tryGetComponent<BlockConnectionComponent>();
    if (!connections) return block;
    ScopedRegionWriteSuppression suppression;
    NeighborBlockDirections directions{};
    auto& directionSet = directions.mDirections.get();
    for (int direction = 0; direction < static_cast<int>(NeighborDirection::Count); ++direction)
        directionSet.insert(static_cast<NeighborDirection>(direction));
    return connections->handleConnectionUpdate(region, block, position, directions);
}
bool projectionStatesMatch(Block const& expected, Block const& actual) {
    if (expected == actual) return true;
    auto const& typeName = expected.getTypeName();
    if (typeName != actual.getTypeName()) return false;

    // Daylight sensors update their output as lighting changes. Treat only
    // the native detector's RedstoneSignal as environmental; other states
    // and the normal/inverted block identity remain strict.
    if (expected.getBlockType().getBlockEntityType() == BlockActorType::DaylightDetector) {
        auto const signal = actual.getState<int>(VanillaStates::RedstoneSignal());
        if (!signal) return false;
        auto const normalized = expected.setState(VanillaStates::RedstoneSignal(), *signal);
        return normalized && *normalized == actual;
    }

    // Java's scaffolding bottom flag is converted to Bedrock's native
    // stability-check marker. This isn't a player-controlled orientation.
    // Keep stability distance and all remaining states strictly compared.
    if (typeName == "minecraft:scaffolding") {
        auto const checked = actual.getState<bool>(VanillaStates::StabilityCheckBit());
        if (!checked) return false;
        auto const normalized = expected.setState(VanillaStates::StabilityCheckBit(), *checked);
        return normalized && *normalized == actual;
    }

    // Bamboo's age/leaves/thickness are dynamic growth states controlled by
    // the engine rather than by player placement. Matching type is sufficient.
    if (typeName == "minecraft:bamboo") return true;
    // Litematic's Java `stage` maps to Bedrock's dynamic `age_bit`, which is
    // reset when a player places a sapling. Ignore only that growth bit; any
    // other present or future sapling state remains part of correction.
    if (isVanillaSaplingType(typeName)) {
        return serializedStatesMatchExcept(expected, actual, "age_bit");
    }

    // Ignore only the dynamic native leaf decay bookkeeping flags. Species,
    // all other block states, and the independent liquid layer remain strict.
    if (typeName.starts_with("minecraft:") && expected.hasProperty(BlockProperty::Leaves)) {
        std::array const decayStates{&VanillaStates::PersistentBit(), &VanillaStates::UpdateBit()};
        auto const* normalized = &expected;
        for (auto const* state : decayStates) {
            auto const value = actual.getState<bool>(*state);
            if (!value) continue;
            auto const next = normalized->setState(*state, *value);
            if (!next) return false;
            normalized = next.as_ptr();
        }
        return *normalized == actual;
    }

    auto stateMatches = [&](auto const& state) {
        using StateValue = typename std::remove_cvref_t<decltype(state)>::Type;
        auto const expectedValue = expected.getState<StateValue>(state);
        auto const actualValue = actual.getState<StateValue>(state);
        return expectedValue && actualValue && *expectedValue == *actualValue;
    };

    // A real door stores its placement state across two blocks: the lower half
    // owns direction/open, the upper half owns hinge. Bedrock may normalize the
    // duplicated fields differently after a structure load, so the complete
    // serialization hash can differ even for a correctly placed door. Check
    // the native Door property too, since tall plants also have upper_block_bit.
    auto const expectedUpper = expected.getState<bool>(VanillaStates::UpperBlockBit());
    if (expected.hasProperty(BlockProperty::Door) && expectedUpper) {
        auto const actualUpper = actual.getState<bool>(VanillaStates::UpperBlockBit());
        if (!actualUpper || *actualUpper != *expectedUpper) return false;
        return *expectedUpper
            ? stateMatches(VanillaStates::DoorHingeBit())
            : serializedHorizontalDirectionMatches(expected, actual)
                && stateMatches(VanillaStates::OpenBit());
    }

    // Trapdoors are single blocks: compare their own placement states instead
    // of treating them like a two-block door.
    auto const expectedOpen = expected.getState<bool>(VanillaStates::OpenBit());
    if (expected.hasProperty(BlockProperty::Trapdoor) && expectedOpen) {
        auto const actualOpen = actual.getState<bool>(VanillaStates::OpenBit());
        return actualOpen && *actualOpen == *expectedOpen
            && stateMatches(VanillaStates::Direction())
            && stateMatches(VanillaStates::UpsideDownBit());
    }

    return false;
}

bool projectionStatesMatch(
    Block const& expected, Block const& actual, IConstBlockSource const& region, BlockPos const& position
) {
    if (projectionStatesMatch(expected, actual)) return true;
    if (expected.getTypeName() != actual.getTypeName()
        || !expected.getTypeName().starts_with("minecraft:")
        || !expected.hasProperty(BlockProperty::Stair)
        || !actual.hasProperty(BlockProperty::Stair)) return false;

    auto const expectedCorner = expected.getState<CornerShape>(BuiltInBlockStates::Corner());
    auto const actualCorner = actual.getState<CornerShape>(BuiltInBlockStates::Corner());
    if (!expectedCorner || !actualCorner
        || *expectedCorner == CornerShape::None || *actualCorner == CornerShape::None) return false;
    auto const actualDirection = actual.getState<int>(VanillaStates::WeirdoDirection());
    if (!actualDirection) return false;
    // Only the direction/corner representation may differ. Palette setters
    // preserve the upside-down flag and every other present or future state.
    auto const alignedDirection = expected.setState(VanillaStates::WeirdoDirection(), *actualDirection);
    if (!alignedDirection) return false;
    auto const aligned = alignedDirection->setState(BuiltInBlockStates::Corner(), static_cast<int>(*actualCorner));
    if (!aligned || !(*aligned == actual)) return false;

    std::vector<AABB> expectedShape, actualShape;
    expected.getBlockType().addAABBs(expected, region, position, nullptr, expectedShape);
    actual.getBlockType().addAABBs(actual, region, position, nullptr, actualShape);
    return sameStairShape(expectedShape, actualShape);
}

// Front face (Facing 0-5) for a block-entity placeholder, read from whichever
// facing state the block actually carries. Chests and similar block entities
// moved from the integer facing_direction to the string
// minecraft:cardinal_direction, so both are handled. Returns -1 when the block
// has no horizontal facing.
int blockFrontFace(Block const& block) {
    for (auto const& [key, value] : block.mSerializationId.get()) {
        if (key != "states") continue;
        if (!value.hold<CompoundTag>()) break;
        for (auto const& [stateKey, stateValue] : value.get<CompoundTag>()) {
            if (stateKey == "facing_direction" && stateValue.getId() == Tag::Type::Int) {
                return stateValue.get<IntTag>().data;
            }
            if (stateKey == "minecraft:cardinal_direction" && stateValue.getId() == Tag::Type::String) {
                std::string const& facing = static_cast<std::string const&>(stateValue.get<StringTag>());
                if (facing == "north") return static_cast<int>(Facing::Name::North);
                if (facing == "south") return static_cast<int>(Facing::Name::South);
                if (facing == "west")  return static_cast<int>(Facing::Name::West);
                if (facing == "east")  return static_cast<int>(Facing::Name::East);
            }
        }
        break;
    }
    return -1;
}

} // namespace lholo::projection::detail
