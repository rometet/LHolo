// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Engine-free .mcstructure writer (LH-05 save side).
//
// Why a hand-written writer instead of the game's own serializer: the 26.60.8
// SDK marks every structure-save entry point `MCNAPI`
// (`StructureTemplateData::save`, `StructureBlockPalette::_saveBlockPalette`,
// `StructureTemplate::save`), which means "declared but not exported by
// LeviLamina.lib". `StructureTemplate::setBlock` is unavailable for the same
// reason, so an edited in-memory structure cannot be handed back to the engine
// to be written. Emitting the little-endian NBT directly keeps the save path
// buildable and, more importantly, unit-testable without Minecraft.
//
// The layout emitted here is the one the loader in StructureFormatLoaders.cpp
// already parses, verified byte-for-byte against a real 26.60 structure file:
//
//   root compound
//     format_version : Int
//     size           : List<Int>[3]
//     structure      : Compound
//       block_indices : List<List<Int>>   (layer 0 = body, layer 1 = liquid)
//       entities      : List<End>         (always empty: LHolo never saves actors)
//       palette       : Compound
//         default     : Compound
//           block_palette       : List<Compound> { name, states, version }
//           block_position_data : Compound { "<cell index>" : { block_entity_data } }
//     structure_world_origin : List<Int>[3]   (only when the source had one)
//
// Deliberate limits, all refused rather than silently truncated:
//   * the volume must be positive, must not overflow and must stay within
//     kMcstructureMaxVolume, because the writer materialises both index layers;
//   * every cell must be inside the volume and reference a real palette entry;
//   * a cell may appear only once (the loader's index formula is positional);
//   * a states/block-entity payload must itself be a valid compound payload,
//     checked with the same BedrockNbtScanner the loader trusts;
//   * the finished file is re-validated before it is returned, so the writer
//     can never hand a corrupt file to the atomic-replace step.

#pragma once

#include "structure/formats/BedrockNbtScanner.h"

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace lholo::structure::detail {

// Serialized compound *payload*: the named-tag children followed by the 0x00
// terminator, i.e. everything after the `0x0A <nameLen> <name>` root header.
// An empty string is treated as an empty compound and emitted as a lone 0x00.
using NbtCompoundPayload = std::string;

struct McstructurePaletteEntry {
    std::string              name;
    NbtCompoundPayload       statesPayload;
    // Absent means "the source did not tell us", in which case the `version`
    // key is omitted instead of inventing a block version the game never
    // claimed. Vanilla treats a missing version as a legacy entry.
    std::optional<std::int32_t> version;
};

inline constexpr std::uint32_t kMcstructureNoExtraPalette = 0xFFFFFFFFu;

struct McstructureCell {
    std::int32_t  x{}, y{}, z{};
    std::uint32_t palette{};
    std::uint32_t extraPalette{kMcstructureNoExtraPalette};
    NbtCompoundPayload blockEntityPayload;
};

inline constexpr std::int32_t  kMcstructureFormatVersion = 1;
// 256^3. Both index layers are materialised as int32 arrays, so a larger
// volume would need more than 128 MiB of scratch before the file is even
// encoded. Refusing is better than an allocation failure mid-save.
inline constexpr std::uint64_t kMcstructureMaxVolume = 16ull * 1024ull * 1024ull;

struct McstructureDocument {
    int                                  sizeX{}, sizeY{}, sizeZ{};
    std::int32_t                         formatVersion{kMcstructureFormatVersion};
    std::vector<McstructurePaletteEntry> palette;
    std::vector<McstructureCell>         cells;
    std::optional<std::array<int, 3>>    worldOrigin;
};

namespace writer_detail {

inline void putU8(std::string& out, std::uint8_t value) {
    out.push_back(static_cast<char>(value));
}
inline void putU16(std::string& out, std::uint16_t value) {
    out.push_back(static_cast<char>(value & 0xFFu));
    out.push_back(static_cast<char>((value >> 8U) & 0xFFu));
}
inline void putI32(std::string& out, std::int32_t value) {
    auto const bits = static_cast<std::uint32_t>(value);
    for (unsigned byte = 0; byte < 4; ++byte)
        out.push_back(static_cast<char>((bits >> (byte * 8U)) & 0xFFu));
}
inline void putName(std::string& out, std::string_view name) {
    if (name.size() > 0xFFFFu) throw std::invalid_argument("mcstructure: NBT name too long");
    putU16(out, static_cast<std::uint16_t>(name.size()));
    out.append(name);
}
inline void putStringTag(std::string& out, std::string_view name, std::string_view value) {
    putU8(out, 8);
    putName(out, name);
    if (value.size() > 0xFFFFu) throw std::invalid_argument("mcstructure: NBT string too long");
    putU16(out, static_cast<std::uint16_t>(value.size()));
    out.append(value);
}
inline void putIntTag(std::string& out, std::string_view name, std::int32_t value) {
    putU8(out, 3);
    putName(out, name);
    putI32(out, value);
}
inline void putIntList(std::string& out, std::string_view name, std::vector<std::int32_t> const& values) {
    putU8(out, 9);
    putName(out, name);
    putU8(out, 3);
    putI32(out, static_cast<std::int32_t>(values.size()));
    for (auto const value : values) putI32(out, value);
}
inline void beginCompound(std::string& out, std::string_view name) {
    putU8(out, 10);
    putName(out, name);
}
inline void endCompound(std::string& out) { putU8(out, 0); }

// A compound payload must be a well-formed child list. Validating it with the
// loader's own scanner means the writer refuses exactly what the loader would
// reject, instead of emitting a file that only fails on the next load.
// An empty payload is the legitimate "no children" case and is emitted as a
// lone terminator, so it is not validated as if it were malformed.
inline void requireCompoundPayload(std::string_view payload, char const* what) {
    if (payload.empty()) return;
    std::string probe;
    probe.reserve(payload.size() + 3);
    probe.append("\x0a\x00\x00", 3);
    probe.append(payload);
    try {
        (void)BedrockNbtScanner{probe, 64, 1024ULL * 1024ULL * 1024ULL}.scan();
    } catch (std::exception const& error) {
        throw std::invalid_argument(
            std::string{"mcstructure: invalid "} + what + " payload: " + error.what());
    }
}

} // namespace writer_detail

// Encodes the document as a complete little-endian .mcstructure file.
// Throws std::invalid_argument for a document the format cannot represent.
[[nodiscard]] inline std::string writeMcstructure(McstructureDocument const& document) {
    using namespace writer_detail;

    if (document.sizeX <= 0 || document.sizeY <= 0 || document.sizeZ <= 0)
        throw std::invalid_argument("mcstructure: size must be positive");
    auto const volume = static_cast<std::uint64_t>(document.sizeX)
        * static_cast<std::uint64_t>(document.sizeY)
        * static_cast<std::uint64_t>(document.sizeZ);
    if (volume == 0 || volume > kMcstructureMaxVolume)
        throw std::invalid_argument("mcstructure: volume outside the supported range");
    if (document.palette.empty())
        throw std::invalid_argument("mcstructure: palette must not be empty");

    for (auto const& entry : document.palette) {
        if (entry.name.empty()) throw std::invalid_argument("mcstructure: palette entry without a name");
        requireCompoundPayload(entry.statesPayload, "states");
    }

    auto const sizeY = static_cast<std::uint64_t>(document.sizeY);
    auto const sizeZ = static_cast<std::uint64_t>(document.sizeZ);
    std::vector<std::int32_t> body(static_cast<std::size_t>(volume), 0);
    std::vector<std::int32_t> extra(static_cast<std::size_t>(volume), -1);
    // Cell index -> serialized block_entity_data payload. Only occupied cells
    // with a block entity appear, so an untouched structure writes an empty
    // block_position_data compound exactly like the source file did.
    std::vector<std::pair<std::uint64_t, NbtCompoundPayload>> blockEntities;
    std::unordered_set<std::uint64_t> seen;
    seen.reserve(document.cells.size());

    for (auto const& cell : document.cells) {
        if (cell.x < 0 || cell.y < 0 || cell.z < 0
            || cell.x >= document.sizeX || cell.y >= document.sizeY || cell.z >= document.sizeZ)
            throw std::invalid_argument("mcstructure: cell outside the structure bounds");
        if (cell.palette >= document.palette.size())
            throw std::invalid_argument("mcstructure: cell references a missing palette entry");
        if (cell.extraPalette != kMcstructureNoExtraPalette
            && cell.extraPalette >= document.palette.size())
            throw std::invalid_argument("mcstructure: cell references a missing extra palette entry");
        auto const index = (static_cast<std::uint64_t>(cell.x) * sizeY
            + static_cast<std::uint64_t>(cell.y)) * sizeZ + static_cast<std::uint64_t>(cell.z);
        if (!seen.insert(index).second)
            throw std::invalid_argument("mcstructure: duplicate cell");
        body[static_cast<std::size_t>(index)] = static_cast<std::int32_t>(cell.palette);
        if (cell.extraPalette != kMcstructureNoExtraPalette)
            extra[static_cast<std::size_t>(index)] = static_cast<std::int32_t>(cell.extraPalette);
        if (!cell.blockEntityPayload.empty()) {
            requireCompoundPayload(cell.blockEntityPayload, "block entity");
            blockEntities.emplace_back(index, cell.blockEntityPayload);
        }
    }

    std::string out;
    out.reserve(static_cast<std::size_t>(volume) * 8 + document.palette.size() * 96 + 256);

    // Root compound with an empty name, matching every Bedrock structure file.
    putU8(out, 10);
    putName(out, {});
    putIntTag(out, "format_version", document.formatVersion);
    putIntList(out, "size", {document.sizeX, document.sizeY, document.sizeZ});

    beginCompound(out, "structure");
    {
        // block_indices: List<List<Int>> with exactly two layers. The outer
        // element type is 9 (List), not 10: each layer is itself a list of
        // Int. The loader rejects more than two layers, and a missing second
        // layer means "no liquid".
        putU8(out, 9);
        putName(out, "block_indices");
        putU8(out, 9);
        putI32(out, 2);
        for (auto const* layer : {&body, &extra}) {
            putU8(out, 3);
            putI32(out, static_cast<std::int32_t>(layer->size()));
            for (auto const value : *layer) putI32(out, value);
        }

        // entities: an empty List<End>. LHolo never captures or saves actors.
        putU8(out, 9);
        putName(out, "entities");
        putU8(out, 0);
        putI32(out, 0);

        beginCompound(out, "palette");
        beginCompound(out, "default");
        {
            putU8(out, 9);
            putName(out, "block_palette");
            putU8(out, 10);
            putI32(out, static_cast<std::int32_t>(document.palette.size()));
            for (auto const& entry : document.palette) {
                // A List<Compound> element carries neither a type byte nor a
                // name: the list header already declared the element type, so
                // the entry is just its children followed by the terminator.
                // Verified against a real 26.60 structure file.
                putStringTag(out, "name", entry.name);
                putU8(out, 10);
                putName(out, "states");
                if (entry.statesPayload.empty()) putU8(out, 0);
                else out.append(entry.statesPayload);
                if (entry.version) putIntTag(out, "version", *entry.version);
                putU8(out, 0); // end of this palette entry
            }

            beginCompound(out, "block_position_data");
            for (auto const& [index, payload] : blockEntities) {
                beginCompound(out, std::to_string(index));
                putU8(out, 10);
                putName(out, "block_entity_data");
                out.append(payload);
                endCompound(out);
            }
            endCompound(out);
        }
        endCompound(out); // default
        endCompound(out); // palette
    }
    endCompound(out); // structure

    if (document.worldOrigin) {
        auto const& origin = *document.worldOrigin;
        putIntList(out, "structure_world_origin", {origin[0], origin[1], origin[2]});
    }
    endCompound(out); // root

    // Never hand out a file the loader would reject.
    try {
        (void)BedrockNbtScanner{out, 64, 1024ULL * 1024ULL * 1024ULL}.scan();
    } catch (std::exception const& error) {
        throw std::invalid_argument(std::string{"mcstructure: writer produced invalid NBT: "} + error.what());
    }
    return out;
}

} // namespace lholo::structure::detail
