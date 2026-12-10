// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "structure/ProjectionEditSave.h"

#include "structure/ProjectionEditRuntime.h"
#include "structure/StructureLoader.h"
#include "structure/StructureSession.h"
#include "structure/formats/McstructureWriter.h"

#include "io/AtomicOutput.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/world/level/block/Block.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace lholo::structure::edit {
namespace {

// A compound's binary NBT is `0x0A <nameLen:u16> <name> <children...> 0x00`.
// The writer wants only the children, so drop the 3-byte empty-name header.
std::string compoundPayload(CompoundTag const& tag) {
    auto bytes = tag.toBinaryNbt(true);
    if (bytes.size() < 4 || static_cast<std::uint8_t>(bytes[0]) != 10) return {};
    auto const nameLength = static_cast<std::uint16_t>(
        static_cast<std::uint8_t>(bytes[1])
        | (static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes[2])) << 8U));
    auto const header = std::size_t{3} + nameLength;
    if (bytes.size() <= header) return {};
    return bytes.substr(header);
}

CompoundTag const* serializedStates(Block const& block) {
    for (auto const& [key, value] : block.mSerializationId.get()) {
        if (key == "states" && value.hold<CompoundTag>()) return &value.get<CompoundTag>();
    }
    return nullptr;
}

// The block's own serialized version, when the game recorded one. Absent stays
// absent: the writer omits the key rather than inventing a version.
std::optional<std::int32_t> serializedVersion(Block const& block) {
    for (auto const& [key, value] : block.mSerializationId.get()) {
        if (key != "version") continue;
        if (value.hold<IntTag>()) return value.get<IntTag>().data;
        return std::nullopt;
    }
    return std::nullopt;
}

// A flat .mcstructure is one cuboid. A composite .lholo or a multi-region
// .litematic cannot be represented without silently dropping regions, so the
// save is refused instead of writing a misleading file.
bool representableAsSingleCuboid(LoadedStructure const& loaded) {
    if (loaded.regions.size() != 1) return false;
    auto const& region = loaded.regions.front();
    return region.x == 0 && region.y == 0 && region.z == 0
        && region.sizeX == loaded.sizeX && region.sizeY == loaded.sizeY
        && region.sizeZ == loaded.sizeZ;
}

} // namespace

SaveResult saveLoadedStructure(std::filesystem::path const& output, std::string& error) {
    auto const loaded = detail::StructureSession::getInstance().loaded();
    if (!loaded) {
        error = "no structure is loaded";
        return SaveResult::NoStructure;
    }
    // Refuse rather than drop: an unapplied overlay is user work that the
    // published structure does not contain yet.
    if (editCount() != 0) {
        error = "unapplied projection edits";
        return SaveResult::PendingEdits;
    }
    if (!representableAsSingleCuboid(*loaded)) {
        error = "the loaded structure is not a single cuboid";
        return SaveResult::UnsupportedSource;
    }

    detail::McstructureDocument document;
    document.sizeX = loaded->sizeX;
    document.sizeY = loaded->sizeY;
    document.sizeZ = loaded->sizeZ;
    document.worldOrigin = loaded->sourceWorldOrigin;

    // One palette entry per distinct native block. `Block` identity is stable
    // for the registry lifetime and already encodes name + states, so two
    // cells share an entry exactly when they are the same block state.
    std::map<Block const*, std::uint32_t> paletteIndex;
    auto const paletteFor = [&](Block const* block) -> std::optional<std::uint32_t> {
        if (!block) return std::nullopt;
        if (auto const found = paletteIndex.find(block); found != paletteIndex.end())
            return found->second;
        detail::McstructurePaletteEntry entry;
        entry.name = block->getTypeName();
        if (entry.name.empty()) return std::nullopt;
        if (auto const* states = serializedStates(*block)) entry.statesPayload = compoundPayload(*states);
        entry.version = serializedVersion(*block);
        auto const index = static_cast<std::uint32_t>(document.palette.size());
        document.palette.push_back(std::move(entry));
        paletteIndex.emplace(block, index);
        return index;
    };

    document.cells.reserve(loaded->renderBlocks.size());
    for (std::size_t index = 0; index < loaded->renderBlocks.size(); ++index) {
        auto const& cell = loaded->renderBlocks[index];
        auto const body = paletteFor(cell.block);
        if (!body) {
            error = "a projected cell has no resolvable block";
            return SaveResult::WriteFailed;
        }
        detail::McstructureCell out;
        out.x = cell.x;
        out.y = cell.y;
        out.z = cell.z;
        out.palette = *body;
        if (cell.liquid) {
            if (auto const liquid = paletteFor(cell.liquid)) out.extraPalette = *liquid;
        }
        if (cell.blockEntityNbt) out.blockEntityPayload = compoundPayload(*cell.blockEntityNbt);
        document.cells.push_back(std::move(out));
    }

    std::string bytes;
    try {
        bytes = detail::writeMcstructure(document);
    } catch (std::exception const& exception) {
        error = exception.what();
        return SaveResult::WriteFailed;
    }

    try {
        auto const written = io::writeOutputAtomically(output, [&](std::filesystem::path const& staged) {
            std::ofstream stream(staged, std::ios::binary | std::ios::trunc);
            if (!stream) return false;
            stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            stream.flush();
            return static_cast<bool>(stream);
        });
        if (!written) {
            error = "the staged file could not be written";
            return SaveResult::WriteFailed;
        }
    } catch (std::exception const& exception) {
        error = exception.what();
        return SaveResult::WriteFailed;
    }
    return SaveResult::Saved;
}

} // namespace lholo::structure::edit
