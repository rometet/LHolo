// LHolo - .mcstructure writer regression checks (LH-05 save side).
//
// The writer is engine-free, so these checks run without Minecraft. They prove
// the two properties that matter for a save path:
//
//   1. the bytes are a valid Bedrock little-endian NBT document that the
//      loader's own scanner accepts, and
//   2. the layout is the one the loader reads back: two index layers, the
//      palette in insertion order, block entities keyed by cell index, and the
//      world origin only when the source had one.
//
// A round trip through the *real* loader needs the game registry, so it is not
// attempted here; the structural assertions below pin the exact wire format
// that the loader's `prepareMcstructure` parses.
#pragma once

#include "structure/formats/McstructureWriter.h"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace lholo::tests {

template <typename Check>
void runMcstructureWriterChecks(Check check) {
    using namespace structure::detail;

    auto expect = [&](bool ok, char const* message) {
        if (!ok) std::fprintf(stderr, "McstructureWriterChecks: %s\n", message);
        check(ok);
    };
    auto rejects = [](auto&& body) {
        try { body(); } catch (std::invalid_argument const&) { return true; } catch (...) { return false; }
        return false;
    };

    // ---- minimal document ---------------------------------------------------
    McstructureDocument document;
    document.sizeX = 2;
    document.sizeY = 1;
    document.sizeZ = 2;
    document.palette.push_back({"minecraft:stone", {}, 18168865});
    document.palette.push_back({"minecraft:water", {}, std::nullopt});
    document.cells.push_back({0, 0, 0, 0, kMcstructureNoExtraPalette, {}});
    document.cells.push_back({1, 0, 0, 0, 1, {}}); // stone body, water layer
    document.cells.push_back({0, 0, 1, 1, kMcstructureNoExtraPalette, {}});

    auto const bytes = writeMcstructure(document);
    expect(!bytes.empty(), "a valid document produces bytes");
    // The writer validates its own output, so a successful return already means
    // the loader's scanner accepts it. Assert that explicitly as well.
    bool scanned{};
    try { (void)BedrockNbtScanner{bytes, 64, 1024ULL * 1024ULL * 1024ULL}.scan(); scanned = true; }
    catch (std::exception const&) {}
    expect(scanned, "the written file is valid Bedrock little-endian NBT");

    // Root header: compound with an empty name.
    expect(static_cast<std::uint8_t>(bytes[0]) == 10, "root is a compound");
    expect(bytes[1] == 0 && bytes[2] == 0, "root name is empty");
    // format_version is the first child: type byte, u16 name length, the name,
    // then the int payload. Derive the offset instead of hard-coding it.
    expect(static_cast<std::uint8_t>(bytes[3]) == 3, "format_version is an Int tag");
    auto const nameLength = static_cast<std::size_t>(
        static_cast<std::uint8_t>(bytes[4])
        | (static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes[5])) << 8U));
    expect(bytes.compare(6, nameLength, "format_version") == 0, "format_version key name");
    auto const readI32 = [&](std::size_t offset) {
        return static_cast<std::int32_t>(
            static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset]))
            | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset + 1])) << 8U)
            | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset + 2])) << 16U)
            | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset + 3])) << 24U));
    };
    expect(readI32(6 + nameLength) == kMcstructureFormatVersion, "format_version is 1");

    // The two index layers must be present and carry the cells we supplied.
    auto const find = [&](std::string_view needle) { return bytes.find(needle); };
    expect(find("block_indices") != std::string::npos, "block_indices is written");
    expect(find("block_palette") != std::string::npos, "block_palette is written");
    expect(find("block_position_data") != std::string::npos, "block_position_data is written");
    expect(find("entities") != std::string::npos, "entities is written");
    expect(find("minecraft:stone") != std::string::npos, "palette names are written");
    expect(find("minecraft:water") != std::string::npos, "liquid palette names are written");
    // The version key is emitted only when the source claimed one.
    expect(find("version") != std::string::npos, "a known palette version is written");
    // No world origin was supplied, so the key must be absent rather than zero.
    expect(find("structure_world_origin") == std::string::npos,
        "an absent world origin is not invented");

    // ---- world origin -------------------------------------------------------
    auto withOrigin = document;
    withOrigin.worldOrigin = std::array<int, 3>{-17, 64, 300};
    auto const originBytes = writeMcstructure(withOrigin);
    expect(originBytes.find("structure_world_origin") != std::string::npos,
        "a supplied world origin is written");
    expect(originBytes.size() > bytes.size(), "the origin adds bytes");

    // ---- refusals -----------------------------------------------------------
    auto bad = document;
    bad.sizeX = 0;
    expect(rejects([&] { (void)writeMcstructure(bad); }), "a zero size is refused");

    bad = document;
    bad.sizeX = 4096; bad.sizeY = 4096; bad.sizeZ = 4096;
    expect(rejects([&] { (void)writeMcstructure(bad); }), "a volume beyond the limit is refused");

    bad = document;
    bad.palette.clear();
    expect(rejects([&] { (void)writeMcstructure(bad); }), "an empty palette is refused");

    bad = document;
    bad.palette[0].name.clear();
    expect(rejects([&] { (void)writeMcstructure(bad); }), "a nameless palette entry is refused");

    bad = document;
    bad.cells.push_back({2, 0, 0, 0, kMcstructureNoExtraPalette, {}});
    expect(rejects([&] { (void)writeMcstructure(bad); }), "a cell outside the bounds is refused");

    bad = document;
    bad.cells.push_back({0, 0, 0, 0, kMcstructureNoExtraPalette, {}});
    expect(rejects([&] { (void)writeMcstructure(bad); }), "a duplicate cell is refused");

    bad = document;
    bad.cells[0].palette = 99;
    expect(rejects([&] { (void)writeMcstructure(bad); }), "a missing palette reference is refused");

    bad = document;
    bad.cells[0].extraPalette = 99;
    expect(rejects([&] { (void)writeMcstructure(bad); }), "a missing extra palette reference is refused");

    bad = document;
    bad.palette[0].statesPayload = std::string("\x08\x00\x01x\xff\xff", 6);
    expect(rejects([&] { (void)writeMcstructure(bad); }), "a malformed states payload is refused");

    bad = document;
    bad.cells[0].blockEntityPayload = std::string("\x08\x00\x01x\xff\xff", 6);
    expect(rejects([&] { (void)writeMcstructure(bad); }), "a malformed block entity payload is refused");
    // ---- block entity and states round trip ---------------------------------
    // Build the payloads byte by byte: hand-counted literals are exactly the
    // kind of off-by-one that would make this test lie about the format.
    auto const u16 = [](std::string& out, std::uint16_t value) {
        out.push_back(static_cast<char>(value & 0xFFu));
        out.push_back(static_cast<char>((value >> 8U) & 0xFFu));
    };
    auto const stringTag = [&](std::string& out, std::string_view name, std::string_view value) {
        out.push_back(8);
        u16(out, static_cast<std::uint16_t>(name.size()));
        out.append(name);
        u16(out, static_cast<std::uint16_t>(value.size()));
        out.append(value);
    };
    auto const intTag = [&](std::string& out, std::string_view name, std::int32_t value) {
        out.push_back(3);
        u16(out, static_cast<std::uint16_t>(name.size()));
        out.append(name);
        for (unsigned byte = 0; byte < 4; ++byte)
            out.push_back(static_cast<char>((static_cast<std::uint32_t>(value) >> (byte * 8U)) & 0xFFu));
    };

    std::string statesPayload;
    stringTag(statesPayload, "facing", "north");
    statesPayload.push_back(0); // compound terminator

    std::string entityPayload;
    intTag(entityPayload, "x", 7);
    entityPayload.push_back(0);

    auto rich = document;
    rich.palette[0].statesPayload = statesPayload;
    rich.cells[0].blockEntityPayload = entityPayload;
    auto const richBytes = writeMcstructure(rich);
    expect(richBytes.find("facing") != std::string::npos, "palette states are written");
    expect(richBytes.find("block_entity_data") != std::string::npos, "block entity data is written");
    expect(richBytes.find("north") != std::string::npos, "state values are written");
    // The block entity is keyed by the flat cell index, which is 0 here.
    expect(richBytes.find("block_entity_data") > richBytes.find("block_position_data"),
        "block entity data sits inside block_position_data");

    // ---- determinism --------------------------------------------------------
    expect(writeMcstructure(document) == bytes, "the same document always encodes identically");

    // ---- independent round trip --------------------------------------------
    // Re-read the writer's own output with a reader that shares no code with
    // it. This is the check that actually pins the wire format: a writer and a
    // reader that agree only because they share a bug would still pass a
    // "scan() accepted it" test.
    struct Reader {
        std::string const& bytes;
        std::size_t        offset{};
        std::uint8_t u8() { return static_cast<std::uint8_t>(bytes[offset++]); }
        std::uint16_t u16() {
            auto const value = static_cast<std::uint16_t>(
                static_cast<std::uint8_t>(bytes[offset])
                | (static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes[offset + 1])) << 8U));
            offset += 2;
            return value;
        }
        std::int32_t i32() {
            auto const value = static_cast<std::int32_t>(
                static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset]))
                | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset + 1])) << 8U)
                | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset + 2])) << 16U)
                | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset + 3])) << 24U));
            offset += 4;
            return value;
        }
        std::string name() {
            auto const length = u16();
            auto value = bytes.substr(offset, length);
            offset += length;
            return value;
        }
        void skip(std::uint8_t type) {
            switch (type) {
            case 1: offset += 1; break;
            case 2: offset += 2; break;
            case 3: offset += 4; break;
            case 4: offset += 8; break;
            case 5: offset += 4; break;
            case 6: offset += 8; break;
            case 7: { auto const n = i32(); offset += static_cast<std::size_t>(n); break; }
            case 8: { auto const n = u16(); offset += n; break; }
            case 9: {
                auto const element = u8();
                auto const n = i32();
                for (std::int32_t i = 0; i < n; ++i) skip(element);
                break;
            }
            case 10: {
                for (;;) {
                    auto const child = u8();
                    if (!child) break;
                    (void)name();
                    skip(child);
                }
                break;
            }
            case 11: { auto const n = i32(); offset += static_cast<std::size_t>(n) * 4; break; }
            case 12: { auto const n = i32(); offset += static_cast<std::size_t>(n) * 8; break; }
            default: break;
            }
        }
    };

    // A document with a non-trivial shape: several palette entries, a liquid
    // layer, a block entity and a world origin.
    auto trip = document;
    trip.sizeX = 3; trip.sizeY = 2; trip.sizeZ = 2;
    trip.worldOrigin = std::array<int, 3>{-5, 70, 12};
    trip.palette.clear();
    trip.palette.push_back({"minecraft:stone", {}, 18168865});
    trip.palette.push_back({"minecraft:oak_stairs", statesPayload, 18168865});
    trip.palette.push_back({"minecraft:water", {}, std::nullopt});
    trip.cells.clear();
    trip.cells.push_back({0, 0, 0, 0, kMcstructureNoExtraPalette, {}});
    trip.cells.push_back({1, 0, 0, 1, kMcstructureNoExtraPalette, {}});
    trip.cells.push_back({2, 1, 1, 0, 2, entityPayload});
    auto const tripBytes = writeMcstructure(trip);

    Reader reader{tripBytes};
    expect(reader.u8() == 10, "round trip: root is a compound");
    expect(reader.name().empty(), "round trip: root name is empty");
    int sizeX = 0, sizeY = 0, sizeZ = 0, paletteCount = 0;
    std::vector<std::int32_t> layers[2];
    std::vector<std::string> paletteNames;
    std::vector<std::int32_t> paletteVersions;
    std::vector<std::int32_t> origin;
    std::size_t blockEntityCount = 0;
    for (;;) {
        auto const childType = reader.u8();
        if (!childType) break;
        auto const childName = reader.name();
        if (childName == "format_version") {
            expect(reader.i32() == kMcstructureFormatVersion, "round trip: format_version");
        } else if (childName == "size") {
            expect(reader.u8() == 3, "round trip: size is a List<Int>");
            auto const count = reader.i32();
            expect(count == 3, "round trip: size has three components");
            sizeX = reader.i32(); sizeY = reader.i32(); sizeZ = reader.i32();
        } else if (childName == "structure_world_origin") {
            expect(reader.u8() == 3, "round trip: origin is a List<Int>");
            auto const count = reader.i32();
            expect(count == 3, "round trip: origin has three components");
            for (std::int32_t i = 0; i < count; ++i) origin.push_back(reader.i32());
        } else if (childName == "structure") {
            for (;;) {
                auto const structureType = reader.u8();
                if (!structureType) break;
                auto const structureName = reader.name();
                if (structureName == "block_indices") {
                    expect(reader.u8() == 9, "round trip: block_indices is a List<List<Int>>");
                    auto const layerCount = reader.i32();
                    expect(layerCount == 2, "round trip: exactly two index layers");
                    for (std::int32_t layer = 0; layer < layerCount; ++layer) {
                        expect(reader.u8() == 3, "round trip: each layer is a List<Int>");
                        auto const count = reader.i32();
                        for (std::int32_t i = 0; i < count; ++i)
                            layers[layer].push_back(reader.i32());
                    }
                } else if (structureName == "entities") {
                    expect(reader.u8() == 0, "round trip: entities is a List<End>");
                    expect(reader.i32() == 0, "round trip: entities is empty");
                } else if (structureName == "palette") {
                    for (;;) {
                        auto const paletteType = reader.u8();
                        if (!paletteType) break;
                        auto const paletteName = reader.name();
                        if (paletteName != "default") { reader.skip(paletteType); continue; }
                        for (;;) {
                            auto const defaultType = reader.u8();
                            if (!defaultType) break;
                            auto const defaultName = reader.name();
                            if (defaultName == "block_palette") {
                                expect(reader.u8() == 10, "round trip: block_palette is a List<Compound>");
                                paletteCount = reader.i32();
                                for (std::int32_t i = 0; i < paletteCount; ++i) {
                                    std::string entryName;
                                    std::int32_t entryVersion = -1;
                                    for (;;) {
                                        auto const fieldType = reader.u8();
                                        if (!fieldType) break;
                                        auto const fieldName = reader.name();
                                        if (fieldName == "name") {
                                            auto const length = reader.u16();
                                            entryName = tripBytes.substr(reader.offset, length);
                                            reader.offset += length;
                                        } else if (fieldName == "version") {
                                            entryVersion = reader.i32();
                                        } else {
                                            reader.skip(fieldType);
                                        }
                                    }
                                    paletteNames.push_back(entryName);
                                    paletteVersions.push_back(entryVersion);
                                }
                            } else if (defaultName == "block_position_data") {
                                for (;;) {
                                    auto const cellType = reader.u8();
                                    if (!cellType) break;
                                    (void)reader.name();
                                    reader.skip(cellType);
                                    ++blockEntityCount;
                                }
                            } else {
                                reader.skip(defaultType);
                            }
                        }
                    }
                } else {
                    reader.skip(structureType);
                }
            }
        } else {
            reader.skip(childType);
        }
    }
    expect(reader.offset == tripBytes.size(), "round trip: the reader consumed the whole file");
    expect(sizeX == 3 && sizeY == 2 && sizeZ == 2, "round trip: size survives");
    expect(paletteCount == 3, "round trip: palette count survives");
    expect(paletteNames.size() == 3 && paletteNames[0] == "minecraft:stone"
        && paletteNames[1] == "minecraft:oak_stairs" && paletteNames[2] == "minecraft:water",
        "round trip: palette order and names survive");
    expect(paletteVersions[0] == 18168865 && paletteVersions[2] == -1,
        "round trip: a known version survives and an unknown one stays absent");
    expect(layers[0].size() == 12 && layers[1].size() == 12,
        "round trip: both layers cover the full volume");
    // Flat index = (x * sizeY + y) * sizeZ + z, with sizeY=2 and sizeZ=2.
    expect(layers[0][0] == 0, "round trip: cell (0,0,0) body");
    expect(layers[0][4] == 1, "round trip: cell (1,0,0) body");
    expect(layers[0][11] == 0, "round trip: cell (2,1,1) body");
    expect(layers[1][11] == 2, "round trip: cell (2,1,1) liquid layer");
    expect(layers[1][0] == -1, "round trip: an unset liquid layer stays -1");
    expect(blockEntityCount == 1, "round trip: exactly one block entity is written");
    expect(origin.size() == 3 && origin[0] == -5 && origin[1] == 70 && origin[2] == 12,
        "round trip: the world origin survives, including a negative coordinate");

    // ---- empty structure ----------------------------------------------------
    // A structure with no occupied cells is legal (all air) and must still
    // produce a loadable file with two full index layers.
    McstructureDocument empty;
    empty.sizeX = 1; empty.sizeY = 1; empty.sizeZ = 1;
    empty.palette.push_back({"minecraft:air", {}, 18168865});
    auto const emptyBytes = writeMcstructure(empty);
    bool emptyScanned{};
    try { (void)BedrockNbtScanner{emptyBytes, 64, 1024ULL * 1024ULL * 1024ULL}.scan(); emptyScanned = true; }
    catch (std::exception const&) {}
    expect(emptyScanned, "an all-air structure is still valid NBT");
    expect(emptyBytes.find("block_entity_data") == std::string::npos,
        "an all-air structure writes no block entity data");
}

} // namespace lholo::tests
