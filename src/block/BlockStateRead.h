// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Value-only readers for a block's serialized state set.
//
// Why this exists: several `VanillaStates::*` accessors are declared `MCNAPI`
// in the 26.60.8 SDK, which marks them as "not available" (deprecated, not
// exported by LeviLamina.lib). Referencing them compiles but fails at link
// time. The block's own `mSerializationId` compound already carries the exact
// state names/values the game serialized, and LHolo's placement, projection and
// Java-conversion paths have always read states from there. These helpers keep
// that single access pattern in one place so a new consumer cannot accidentally
// reintroduce a deprecated accessor.
//
// The readers never guess: an absent state, an unsupported tag type or a block
// without a serialized state set all return `std::nullopt`, and callers keep
// their own documented default.

#pragma once

#include "mc/deps/nbt/CompoundTag.h"
#include "mc/world/level/block/Block.h"

#include <optional>
#include <string_view>

namespace lholo::block {

// Returns the "states" compound of a block's serialized id, or null when the
// block has no serialized state set (for example an unregistered placeholder).
[[nodiscard]] inline CompoundTag const* serializedBlockStates(Block const& block) {
    for (auto const& [key, value] : block.mSerializationId.get()) {
        if (key == "states" && value.hold<CompoundTag>()) return &value.get<CompoundTag>();
    }
    return nullptr;
}

// Reads one integral state as an int. Byte/Short/Int/Int64 are accepted because
// Bedrock serializes small enumerations as bytes and counters as ints.
[[nodiscard]] inline std::optional<int> serializedIntState(Block const& block, std::string_view name) {
    auto const* states = serializedBlockStates(block);
    if (!states) return std::nullopt;
    auto const found = states->mTags.find(name);
    if (found == states->mTags.end()) return std::nullopt;
    auto const& value = found->second;
    switch (value.getId()) {
    case Tag::Type::Byte:  return static_cast<int>(value.get<ByteTag>().data);
    case Tag::Type::Short: return static_cast<int>(value.get<ShortTag>().data);
    case Tag::Type::Int:   return value.get<IntTag>().data;
    case Tag::Type::Int64: return static_cast<int>(value.get<Int64Tag>().data);
    default:               return std::nullopt;
    }
}

// Reads one boolean state. Bedrock stores these as bytes; a numeric zero is
// false and any other numeric value is true.
[[nodiscard]] inline std::optional<bool> serializedBoolState(Block const& block, std::string_view name) {
    if (auto const value = serializedIntState(block, name)) return *value != 0;
    return std::nullopt;
}

} // namespace lholo::block
