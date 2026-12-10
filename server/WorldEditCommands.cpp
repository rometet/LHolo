// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "WorldEditCommands.h"

#include <string>

#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/command/Optional.h"
#include "ll/api/mod/NativeMod.h"

#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/dimension/Dimension.h"

#include "ServerConfig.h"
#include "SyncService.h"
#include "worldedit/WorldEditPolicy.h"
#include "worldedit/WorldEditRuntime.h"

namespace lholo::sync {
namespace worldedit_command_detail {

using namespace worldedit;

// Command parameter types must have external linkage (boost::pfr reflects them).
struct FillParams {
    int         x1{};
    int         y1{};
    int         z1{};
    int         x2{};
    int         y2{};
    int         z2{};
    std::string block;
};

struct ReplaceParams {
    int         x1{};
    int         y1{};
    int         z1{};
    int         x2{};
    int         y2{};
    int         z2{};
    std::string from;
    std::string to;
};

struct BoxParams {
    int x1{};
    int y1{};
    int z1{};
    int x2{};
    int y2{};
    int z2{};
};

struct NoParams {};

// Clone/move take a source box and a destination origin.
struct CloneParams {
    int x1{};
    int y1{};
    int z1{};
    int x2{};
    int y2{};
    int z2{};
    int dx{};
    int dy{};
    int dz{};
};

// Paste takes a source box, a destination origin and the projection transform.
// The source cells are read from the world at plan time, so a paste copies what
// is actually there (including block entities) rather than a stale snapshot.
struct PasteParams {
    int x1{};
    int y1{};
    int z1{};
    int x2{};
    int y2{};
    int z2{};
    int dx{};
    int dy{};
    int dz{};
    int rotation{};
    int mirror{};
};

// Grid paste repeats the source box at a fixed XYZ spacing.
struct GridPasteParams {
    int x1{};
    int y1{};
    int z1{};
    int x2{};
    int y2{};
    int z2{};
    int dx{};
    int dy{};
    int dz{};
    int spacingX{};
    int spacingY{};
    int spacingZ{};
    int countX{};
    int countY{};
    int countZ{};
    int rotation{};
    int mirror{};
};

// The live config is owned by SyncService; this accessor keeps the command
// handlers from caching a stale copy across a /lholosync reload.
EditLimits currentLimits() {
    auto const& config = SyncService::instance().config();
    EditLimits limits;
    limits.enabled = config.worldEditEnabled;
    limits.requireOperator = config.worldEditRequireOperator;
    limits.maxCells = config.worldEditMaxCells;
    limits.maxExtent = config.worldEditMaxExtent;
    // An all-zero fence means "no additional bound"; a real fence must be a
    // valid box, otherwise it would refuse every edit.
    RegionBox fence{
        {config.worldEditMin[0], config.worldEditMin[1], config.worldEditMin[2]},
        {config.worldEditMax[0], config.worldEditMax[1], config.worldEditMax[2]}};
    if (fence.valid()) limits.worldBounds = fence;
    return limits;
}

// Builds the request from the command origin. The role comes from the same
// server-derived identity the sync service uses, never from a client claim.
EditRequest requestFor(CommandOrigin const& origin, RegionBox box) {
    EditRequest request;
    request.box = box;
    request.isOperator = origin.getPermissionsLevel() >= CommandPermissionLevel::GameDirectors;
    request.role = request.isOperator ? EditRole::Admin : EditRole::Member;
    request.actorKey = origin.getName();
    request.operationRunning = worldedit::progress().running();
    return request;
}

// Normalises two corners into an inclusive-min / exclusive-max box. The command
// takes inclusive corners because that is how a player reads coordinates.
RegionBox boxFrom(BoxParams const& params) {
    RegionBox box;
    box.min = {std::min(params.x1, params.x2), std::min(params.y1, params.y2), std::min(params.z1, params.z2)};
    box.max = {std::max(params.x1, params.x2) + 1, std::max(params.y1, params.y2) + 1,
        std::max(params.z1, params.z2) + 1};
    return box;
}

EditTarget targetFor(CommandOrigin const& origin) {
    EditTarget target;
    if (auto const* dimension = origin.getDimension()) {
        target.dimensionId = static_cast<int>(dimension->getDimensionId());
    }
    return target;
}

void report(CommandOutput& output, EditRefusal refusal) {
    if (refusal == EditRefusal::None) {
        output.success("world edit queued");
        return;
    }
    output.error("world edit refused: {}", editRefusalName(refusal));
}

// Reads the source box into value-only paste cells. The read happens on the
// command thread, which is the BlockSource owner, and only fully loaded cells
// are captured: a paste must never force-load a chunk as a side effect.
std::optional<std::vector<PasteCell>> capturePasteCells(
    CommandOrigin const& origin, RegionBox const& source, std::string& error
) {
    auto const* dimension = origin.getDimension();
    if (!dimension) {
        error = "the command has no dimension";
        return std::nullopt;
    }
    auto& blockSource = dimension->getBlockSourceFromMainChunkSource();
    std::vector<PasteCell> cells;
    cells.reserve(static_cast<std::size_t>(source.volume()));
    for (int x = source.min.x; x < source.max.x; ++x)
        for (int y = source.min.y; y < source.max.y; ++y)
            for (int z = source.min.z; z < source.max.z; ++z) {
                BlockPos const pos{x, y, z};
                if (!blockSource.areChunksFullyLoaded(pos, 0)) continue;
                auto const& block = blockSource.getBlock(pos);
                if (block.isAir()) continue;
                PasteCell cell;
                cell.local = {x - source.min.x, y - source.min.y, z - source.min.z};
                cell.block.name = block.getTypeName();
                for (auto const& [key, value] : block.mSerializationId.get()) {
                    if (key != "states" || !value.hold<CompoundTag>()) continue;
                    auto bytes = value.get<CompoundTag>().toBinaryNbt(true);
                    if (bytes.size() < 4 || static_cast<std::uint8_t>(bytes[0]) != 10) break;
                    auto const nameLength = static_cast<std::uint16_t>(
                        static_cast<std::uint8_t>(bytes[1])
                        | (static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes[2])) << 8U));
                    auto const header = std::size_t{3} + nameLength;
                    if (bytes.size() <= header) break;
                    cell.block.statePayload = bytes.substr(header);
                    break;
                }
                cells.push_back(std::move(cell));
            }
    if (cells.empty()) {
        error = "the source box has no loaded, non-air cells";
        return std::nullopt;
    }
    return cells;
}

} // namespace worldedit_command_detail

bool registerWorldEditCommands() {
    using namespace worldedit_command_detail;
    using namespace worldedit;
    auto& cmd = ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
        "lholoedit",
        "LHolo permission-gated world editing",
        CommandPermissionLevel::GameDirectors
    );

    cmd.overload<FillParams>()
        .text("fill")
        .required("x1").required("y1").required("z1")
        .required("x2").required("y2").required("z2")
        .required("block")
        .execute([](CommandOrigin const& origin, CommandOutput& output, FillParams const& params) {
            auto const box = boxFrom({params.x1, params.y1, params.z1, params.x2, params.y2, params.z2});
            auto const refusal = beginFill(currentLimits(), requestFor(origin, box), targetFor(origin), params.block);
            report(output, refusal);
        });

    cmd.overload<ReplaceParams>()
        .text("replace")
        .required("x1").required("y1").required("z1")
        .required("x2").required("y2").required("z2")
        .required("from").required("to")
        .execute([](CommandOrigin const& origin, CommandOutput& output, ReplaceParams const& params) {
            auto const box = boxFrom({params.x1, params.y1, params.z1, params.x2, params.y2, params.z2});
            auto const refusal = beginReplace(
                currentLimits(), requestFor(origin, box), targetFor(origin), params.from, params.to);
            report(output, refusal);
        });

    cmd.overload<BoxParams>()
        .text("delete")
        .required("x1").required("y1").required("z1")
        .required("x2").required("y2").required("z2")
        .execute([](CommandOrigin const& origin, CommandOutput& output, BoxParams const& params) {
            auto const box = boxFrom(params);
            auto const refusal = beginDelete(currentLimits(), requestFor(origin, box), targetFor(origin));
            report(output, refusal);
        });

    cmd.overload<CloneParams>()
        .text("clone")
        .required("x1").required("y1").required("z1")
        .required("x2").required("y2").required("z2")
        .required("dx").required("dy").required("dz")
        .execute([](CommandOrigin const& origin, CommandOutput& output, CloneParams const& params) {
            auto const source = boxFrom({params.x1, params.y1, params.z1, params.x2, params.y2, params.z2});
            auto const refusal = beginClone(
                currentLimits(), requestFor(origin, source), targetFor(origin), source,
                {params.dx, params.dy, params.dz});
            report(output, refusal);
        });

    cmd.overload<CloneParams>()
        .text("move")
        .required("x1").required("y1").required("z1")
        .required("x2").required("y2").required("z2")
        .required("dx").required("dy").required("dz")
        .execute([](CommandOrigin const& origin, CommandOutput& output, CloneParams const& params) {
            auto const source = boxFrom({params.x1, params.y1, params.z1, params.x2, params.y2, params.z2});
            auto const refusal = beginMove(
                currentLimits(), requestFor(origin, source), targetFor(origin), source,
                {params.dx, params.dy, params.dz});
            report(output, refusal);
        });

    // Paste: copy the source box to the destination origin with the projection
    // rotation/mirror. The source is captured as value-only cells, so the
    // operation is a real copy (states and block entities included) rather than
    // a uniform fill.
    cmd.overload<PasteParams>()
        .text("paste")
        .required("x1").required("y1").required("z1")
        .required("x2").required("y2").required("z2")
        .required("dx").required("dy").required("dz")
        .required("rotation").required("mirror")
        .execute([](CommandOrigin const& origin, CommandOutput& output, PasteParams const& params) {
            auto const source = boxFrom({params.x1, params.y1, params.z1, params.x2, params.y2, params.z2});
            std::string error;
            auto const cells = capturePasteCells(origin, source, error);
            if (!cells) {
                output.error("paste refused: {}", error);
                return;
            }
            auto const size = BlockPos3{
                source.max.x - source.min.x, source.max.y - source.min.y, source.max.z - source.min.z};
            auto const refusal = beginPaste(
                currentLimits(), requestFor(origin, source), targetFor(origin), *cells, size,
                params.rotation, params.mirror, {params.dx, params.dy, params.dz});
            report(output, refusal);
        });

    // Grid paste: repeat the source box at a fixed XYZ spacing. The spacing must
    // be at least the transformed extent on each axis, otherwise copies would
    // overlap and the later copy would silently win; that is refused by the
    // planner, not clamped.
    cmd.overload<GridPasteParams>()
        .text("gridpaste")
        .required("x1").required("y1").required("z1")
        .required("x2").required("y2").required("z2")
        .required("dx").required("dy").required("dz")
        .required("spacingX").required("spacingY").required("spacingZ")
        .required("countX").required("countY").required("countZ")
        .required("rotation").required("mirror")
        .execute([](CommandOrigin const& origin, CommandOutput& output, GridPasteParams const& params) {
            auto const source = boxFrom({params.x1, params.y1, params.z1, params.x2, params.y2, params.z2});
            std::string error;
            auto const cells = capturePasteCells(origin, source, error);
            if (!cells) {
                output.error("grid paste refused: {}", error);
                return;
            }
            auto const size = BlockPos3{
                source.max.x - source.min.x, source.max.y - source.min.y, source.max.z - source.min.z};
            auto const plans = planGridPasteCells(
                *cells, size, params.rotation, params.mirror, {params.dx, params.dy, params.dz},
                {params.spacingX, params.spacingY, params.spacingZ},
                {params.countX, params.countY, params.countZ});
            if (plans.empty()) {
                output.error("grid paste refused: the spacing is smaller than the extent, "
                             "a count is zero, or the total exceeds the bound");
                return;
            }
            // Plan every copy first so a refused copy cannot leave a partial
            // grid behind: the queue admits exactly one operation, and the
            // whole grid is one operation.
            auto const refusal = beginGridPaste(
                currentLimits(), requestFor(origin, source), targetFor(origin), *cells, size,
                params.rotation, params.mirror, {params.dx, params.dy, params.dz},
                {params.spacingX, params.spacingY, params.spacingZ},
                {params.countX, params.countY, params.countZ});
            report(output, refusal);
        });

    cmd.overload<NoParams>().text("status").execute(
        [](CommandOrigin const&, CommandOutput& output, NoParams const&) {
            auto const progress = worldedit::progress();
            output.success("world edit {}: {}/{} cells, {}/{} batches{}",
                editPhaseName(progress.phase),
                progress.appliedCells,
                progress.plannedCells,
                progress.completedBatches,
                progress.batches,
                progress.historyTruncated ? " (history truncated)" : "");
        }
    );

    cmd.overload<NoParams>().text("cancel").execute(
        [](CommandOrigin const&, CommandOutput& output, NoParams const&) {
            worldedit::cancel();
            output.success("world edit cancellation requested");
        }
    );

    cmd.overload<NoParams>().text("undo").execute(
        [](CommandOrigin const&, CommandOutput& output, NoParams const&) {
            if (worldedit::undoLast()) {
                output.success("world edit undone");
            } else {
                output.error("nothing to undo, or the world could not be restored");
            }
        }
    );

    return true;
}

} // namespace lholo::sync
