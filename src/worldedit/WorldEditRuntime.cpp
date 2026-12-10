// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Native world-edit adapter (LH-06 .. LH-09).
//
// This is the ONLY translation unit in the world-edit feature that touches
// Minecraft. Everything above it (policy, queue, journal, batching, paste
// planning) is engine-free and unit tested; this file converts those values to
// `BlockPos` / `Block const*` and performs the actual writes.
//
// Safety rules enforced here, not in the caller:
//   * every write goes through the same admission policy, re-checked at the
//     moment of execution so a permission change between planning and running
//     cannot be bypassed;
//   * a batch is applied cell by cell, and every cell that was changed is
//     recorded with its previous state BEFORE the write, so a rollback can
//     restore it;
//   * a cell whose chunk is not fully loaded is skipped and reported, never
//     force-loaded: loading chunks as a side effect of an edit would change the
//     world beyond what the caller asked for;
//   * block entities are captured and restored, because a chest that loses its
//     contents to a fill is data loss, not a cosmetic difference;
//   * the world is only touched on the owning thread. A batch executed from
//     another thread is refused rather than corrupting the chunk cache.
//
// Threading: `tick()` runs on the server/game thread. The queue is stepped one
// batch per tick so a large operation cannot stall the server.

#include "worldedit/WorldEditRuntime.h"

#include "block/BlockStateRead.h"
#include "structure/formats/McstructureWriter.h"
#include "worldedit/WorldEditPaste.h"

#include "ll/api/service/Bedrock.h"
#include "mc/dataloadhelper/DefaultDataLoadHelper.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockChangeContext.h"
#include "mc/world/level/block/StatelessBlockChangeContext.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/dimension/Dimension.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace lholo::worldedit {
namespace {

std::mutex gMutex;
EditQueue  gQueue;
EditTarget gTarget;
// The block each planned operation writes. Resolved once at plan time so a
// registry change mid-operation cannot make different cells disagree.
Block const* gAfterBlock{};
Block const* gFromBlock{};
// Paste source map: destination cell -> the block identity to write there.
// Empty for a plain fill/replace/delete, which writes one uniform block.
std::map<std::pair<int, std::pair<int, int>>, BlockStateRef> gPasteMap;
// Clone/move: the source box to read from and the destination origin the copy
// is written at. The offset is relative to the destination origin, so a
// multi-batch clone copies the right cells in every batch.
std::optional<RegionBox> gCloneSource;
std::optional<BlockPos3> gCloneDestinationOrigin;
// A move clears its source only after the copy completed. The clear is deferred
// to the NEXT tick so the last copy batch and a potentially large clear never
// run in the same tick.
std::optional<RegionBox> gPendingMoveClear;
// Resolved-name cache. Block identities are registry-owned and stable, but the
// cache is dropped on reset so a world change cannot keep a stale pointer.
std::map<std::string, Block const*> gResolved;
// The thread that owns the BlockSource. A batch from any other thread is
// refused: BlockSource read/write queries mutate the owner-thread chunk cache.
std::thread::id gOwnerThread{};

Block const* resolveBlock(std::string const& name) {
    if (name.empty()) return nullptr;
    if (auto const found = gResolved.find(name); found != gResolved.end()) return found->second;
    auto const block = Block::tryGetFromRegistry(HashedString{name});
    auto const* value = block ? &*block : nullptr;
    gResolved.emplace(name, value);
    return value;
}

// Resolves a captured block identity (name + serialized state payload) back to
// a native block. The payload is the same compound-children payload the
// .mcstructure writer emits (no `0x0A <nameLen> <name>` header), so it is
// re-wrapped with an empty-name compound header before parsing. An unknown name
// or an unparsable payload is a refusal, never a silent air.
Block const* resolveState(BlockStateRef const& ref) {
    if (ref.empty()) return nullptr;
    if (ref.statePayload.empty()) return resolveBlock(ref.name);
    std::string probe;
    probe.reserve(ref.statePayload.size() + 3);
    probe.append("\x0a\x00\x00", 3);
    probe.append(ref.statePayload);
    auto parsed = CompoundTag::fromBinaryNbt(probe, true);
    if (!parsed) return nullptr;
    Block::BlockStatesType states;
    for (auto const& [key, value] : parsed->mTags) {
        switch (value.getId()) {
        case Tag::Type::Byte:   states.emplace_back(key, static_cast<int>(value.get<ByteTag>().data)); break;
        case Tag::Type::Short:  states.emplace_back(key, static_cast<int>(value.get<ShortTag>().data)); break;
        case Tag::Type::Int:    states.emplace_back(key, value.get<IntTag>().data); break;
        case Tag::Type::Int64:  states.emplace_back(key, static_cast<int>(value.get<Int64Tag>().data)); break;
        case Tag::Type::Float:  states.emplace_back(key, value.get<FloatTag>().data); break;
        case Tag::Type::Double: states.emplace_back(key, static_cast<float>(value.get<DoubleTag>().data)); break;
        case Tag::Type::String: states.emplace_back(key, std::string{value.get<StringTag>()}); break;
        // A state type the registry cannot accept is a refusal, not a guess.
        default: return nullptr;
        }
    }
    auto const block = Block::tryGetFromRegistry(HashedString{ref.name}, states);
    return block ? &*block : nullptr;
}

// The serialized state payload of a block, in the same form the .mcstructure
// writer consumes. Used to compare "same block state" and to journal a cell.
std::string statePayload(Block const& block) {
    for (auto const& [key, value] : block.mSerializationId.get()) {
        if (key != "states" || !value.hold<CompoundTag>()) continue;
        auto bytes = value.get<CompoundTag>().toBinaryNbt(true);
        // Strip the `0x0A <nameLen> <name>` header, keeping the children.
        if (bytes.size() < 4 || static_cast<std::uint8_t>(bytes[0]) != 10) return {};
        auto const nameLength = static_cast<std::uint16_t>(
            static_cast<std::uint8_t>(bytes[1])
            | (static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes[2])) << 8U));
        auto const header = std::size_t{3} + nameLength;
        if (bytes.size() <= header) return {};
        return bytes.substr(header);
    }
    return {};
}

BlockStateRef describe(Block const& block) {
    BlockStateRef ref;
    ref.name = block.getTypeName();
    ref.statePayload = statePayload(block);
    return ref;
}

// A block entity's saved payload, or empty when the cell has none. Captured
// before a write so a chest's contents can be restored by undo.
std::string blockEntityPayload(BlockSource& source, BlockPos const& pos) {
    auto const* entity = source.getBlockEntity(pos);
    if (!entity) return {};
    CompoundTag tag;
    // saveBlockData writes the position/id fields the loader expects; the
    // generic save() needs a SaveContext this adapter does not own.
    entity->saveBlockData(tag, source);
    auto bytes = tag.toBinaryNbt(true);
    if (bytes.size() < 4 || static_cast<std::uint8_t>(bytes[0]) != 10) return {};
    auto const nameLength = static_cast<std::uint16_t>(
        static_cast<std::uint8_t>(bytes[1])
        | (static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes[2])) << 8U));
    auto const header = std::size_t{3} + nameLength;
    if (bytes.size() <= header) return {};
    return bytes.substr(header);
}

// Restores a captured block-entity payload onto the cell that was just written.
// A payload that cannot be parsed is reported, not swallowed: a chest whose
// contents silently vanished is exactly the data loss this journal exists for.
bool restoreBlockEntity(BlockSource& source, BlockPos const& pos, std::string const& payload) {
    if (payload.empty()) return true;
    std::string probe;
    probe.reserve(payload.size() + 3);
    probe.append("\x0a\x00\x00", 3);
    probe.append(payload);
    auto parsed = CompoundTag::fromBinaryNbt(probe, true);
    if (!parsed) return false;
    auto* entity = source.getBlockEntity(pos);
    if (!entity) return false;
    DefaultDataLoadHelper helper;
    entity->loadBlockData(*parsed, source, helper);
    return true;
}

BlockSource* blockSourceFor(EditTarget target) {
    auto const level = ll::service::getLevel();
    if (!level) return nullptr;
    // Level::getDimension returns a WeakRef; lock() yields the StackRefResult
    // the rest of the engine uses. A dead reference means the dimension was
    // torn down, which is a refusal, not a crash.
    auto dimension = level->getDimension(static_cast<DimensionType>(target.dimensionId)).lock();
    if (!dimension) return nullptr;
    return &dimension->getBlockSourceFromMainChunkSource();
}

// The change context a normal command-driven edit uses. `Commands` keeps the
// game's own tick scheduling and neighbour history behaviour, so an edit looks
// like a command edit rather than an unexplained world mutation.
BlockChangeContext const& editChangeContext() {
    static BlockChangeContext const context = [] {
        BlockChangeContext value{};
        value.mContextSource = StatelessBlockChangeContext::Commands;
        value.mCommandVersion = 1;
        value.mTickSchedulingEnabled = true;
        return value;
    }();
    return context;
}

// Applies one batch. Every cell is read BEFORE it is written so the journal has
// the exact previous state; a cell whose chunk is not loaded is skipped.
std::vector<CellChange> applyBatch(RegionBox const& batch) {
    std::vector<CellChange> changes;
    auto* source = blockSourceFor(gTarget);
    if (!source) throw std::runtime_error("world is not available");
    if (gOwnerThread != std::thread::id{} && std::this_thread::get_id() != gOwnerThread)
        throw std::runtime_error("world edit outside the BlockSource owner thread");

    BlockPos const min{batch.min.x, batch.min.y, batch.min.z};
    BlockPos const max{batch.max.x - 1, batch.max.y - 1, batch.max.z - 1};
    if (!source->areChunksFullyLoaded(min, max))
        throw std::runtime_error("the selection is not fully loaded");

    // A clone/move reads its source cells first, so the copy is a snapshot of
    // the world at the moment the batch runs rather than a live alias. The
    // snapshot is keyed by the SOURCE cell and holds the identity to write.
    std::map<std::pair<int, std::pair<int, int>>, BlockStateRef> cloneSnapshot;
    if (gCloneSource) {
        auto const& from = *gCloneSource;
        for (int x = from.min.x; x < from.max.x; ++x)
            for (int y = from.min.y; y < from.max.y; ++y)
                for (int z = from.min.z; z < from.max.z; ++z) {
                    BlockPos const pos{x, y, z};
                    if (!source->areChunksFullyLoaded(pos, 0)) continue;
                    cloneSnapshot.emplace(
                        std::make_pair(x, std::make_pair(y, z)), describe(source->getBlock(pos)));
                }
    }

    changes.reserve(static_cast<std::size_t>(batch.volume()));
    for (int x = batch.min.x; x < batch.max.x; ++x) {
        for (int y = batch.min.y; y < batch.max.y; ++y) {
            for (int z = batch.min.z; z < batch.max.z; ++z) {
                BlockPos const pos{x, y, z};
                auto const& current = source->getBlock(pos);

                // Decide the target block for this cell.
                Block const* target = gAfterBlock;
                if (!gPasteMap.empty()) {
                    // Paste: the destination cell maps to a source-local cell
                    // whose captured identity is written here.
                    auto const found = gPasteMap.find(std::make_pair(x, std::make_pair(y, z)));
                    if (found == gPasteMap.end()) continue;
                    target = resolveState(found->second);
                    if (!target) continue;
                } else if (gCloneSource && gCloneDestinationOrigin) {
                    // Clone/move: the destination cell maps to the same offset
                    // inside the source box. The offset is relative to the
                    // DESTINATION ORIGIN, not to the current batch, so a
                    // multi-batch clone copies the right cells in every batch.
                    auto const& from = *gCloneSource;
                    auto const& origin = *gCloneDestinationOrigin;
                    auto const localX = from.min.x + (x - origin.x);
                    auto const localY = from.min.y + (y - origin.y);
                    auto const localZ = from.min.z + (z - origin.z);
                    auto const snapshot = cloneSnapshot.find(
                        std::make_pair(localX, std::make_pair(localY, localZ)));
                    if (snapshot == cloneSnapshot.end()) continue;
                    target = resolveState(snapshot->second);
                    if (!target) continue;
                }
                if (!target) continue;
                // A replace only touches matching cells; a fill touches all.
                if (gFromBlock && &current != gFromBlock) continue;
                if (&current == target) continue; // already correct

                CellChange change;
                change.pos = {x, y, z};
                change.before = describe(current);
                change.blockEntityPayload = blockEntityPayload(*source, pos);
                change.hadBlockEntity = !change.blockEntityPayload.empty();
                change.after = describe(*target);

                // Update flags 3 = notify neighbours + update lighting, which is
                // what a normal player placement does. No sync message: this is
                // a server-side authoritative write.
                if (!source->setBlock(pos, *target, 3, nullptr, editChangeContext())) continue;
                changes.push_back(std::move(change));
            }
        }
    }
    return changes;
}

// Restores one journal entry, newest cell first so a cell written twice in one
// batch ends at its original value. The captured block entity is restored after
// the block itself, because writing the block destroys the entity that was
// there.
bool restoreEntry(EditJournalEntry const& entry) {
    auto* source = blockSourceFor(gTarget);
    if (!source) return false;
    if (gOwnerThread != std::thread::id{} && std::this_thread::get_id() != gOwnerThread) return false;
    bool ok = true;
    for (auto it = entry.changes.rbegin(); it != entry.changes.rend(); ++it) {
        auto const* block = resolveState(it->before);
        if (!block) { ok = false; continue; }
        BlockPos const pos{it->pos.x, it->pos.y, it->pos.z};
        if (!source->setBlock(pos, *block, 3, nullptr, editChangeContext())) { ok = false; continue; }
        if (it->hadBlockEntity && !restoreBlockEntity(*source, pos, it->blockEntityPayload))
            ok = false;
    }
    return ok;
}

// Clears the source box of a move after the copy completed. The clear is a
// normal journaled delete, so a move can be undone like any other edit.
std::vector<CellChange> clearSourceBox(RegionBox const& sourceBox) {
    std::vector<CellChange> changes;
    auto* source = blockSourceFor(gTarget);
    if (!source) throw std::runtime_error("world is not available");
    auto const* air = resolveBlock("minecraft:air");
    if (!air) throw std::runtime_error("minecraft:air is not registered");
    for (int x = sourceBox.min.x; x < sourceBox.max.x; ++x)
        for (int y = sourceBox.min.y; y < sourceBox.max.y; ++y)
            for (int z = sourceBox.min.z; z < sourceBox.max.z; ++z) {
                BlockPos const pos{x, y, z};
                if (!source->areChunksFullyLoaded(pos, 0)) continue;
                auto const& current = source->getBlock(pos);
                if (current.isAir()) continue;
                CellChange change;
                change.pos = {x, y, z};
                change.before = describe(current);
                change.blockEntityPayload = blockEntityPayload(*source, pos);
                change.hadBlockEntity = !change.blockEntityPayload.empty();
                change.after = describe(*air);
                if (!source->setBlock(pos, *air, 3, nullptr, editChangeContext())) continue;
                changes.push_back(std::move(change));
            }
    return changes;
}

void clearPlan() {
    gAfterBlock = nullptr;
    gFromBlock = nullptr;
    gPasteMap.clear();
    gCloneSource.reset();
    gCloneDestinationOrigin.reset();
}

} // namespace

bool install() {
    std::lock_guard lock(gMutex);
    gOwnerThread = std::this_thread::get_id();
    return true;
}

void uninstall() {
    std::lock_guard lock(gMutex);
    gQueue.reset();
    gResolved.clear();
    clearPlan();
    gOwnerThread = {};
}

void tick() {
    std::lock_guard lock(gMutex);
    // A move clears its source only after the copy completed, and only on the
    // NEXT tick, so the last copy batch and a potentially large clear never run
    // in the same tick. A cancelled or failed copy never deletes the original.
    if (gPendingMoveClear) {
        auto const sourceBox = *gPendingMoveClear;
        gPendingMoveClear.reset();
        gQueue.appendJournal("move: clear source", [&] { return clearSourceBox(sourceBox); });
        return;
    }
    if (!gQueue.progress().running()) return;
    auto const moreWork = gQueue.step(applyBatch, restoreEntry);
    if (!moreWork && gQueue.progress().phase == EditPhase::Completed
        && gCloneSource && gCloneDestinationOrigin) {
        // The copy completed. Queue the source clear for the next tick; the
        // clone plan itself is retired so a later tick cannot copy again.
        gPendingMoveClear = gCloneSource;
        gCloneSource.reset();
        gCloneDestinationOrigin.reset();
    }
}

EditRefusal beginFill(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    std::string const& blockName
) {
    std::lock_guard lock(gMutex);
    auto const* block = resolveBlock(blockName);
    auto resolved = request;
    resolved.patternResolved = block != nullptr;
    auto const refusal = gQueue.begin(limits, resolved, "fill " + blockName);
    if (refusal != EditRefusal::None) return refusal;
    gTarget = target;
    clearPlan();
    gAfterBlock = block;
    return EditRefusal::None;
}

EditRefusal beginReplace(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    std::string const& fromBlockName,
    std::string const& toBlockName
) {
    std::lock_guard lock(gMutex);
    auto const* from = resolveBlock(fromBlockName);
    auto const* to = resolveBlock(toBlockName);
    auto resolved = request;
    resolved.patternResolved = from != nullptr && to != nullptr;
    auto const refusal = gQueue.begin(limits, resolved, "replace " + fromBlockName + " -> " + toBlockName);
    if (refusal != EditRefusal::None) return refusal;
    gTarget = target;
    clearPlan();
    gAfterBlock = to;
    gFromBlock = from;
    return EditRefusal::None;
}

EditRefusal beginDelete(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target
) {
    std::lock_guard lock(gMutex);
    auto const* air = resolveBlock("minecraft:air");
    auto resolved = request;
    resolved.patternResolved = air != nullptr;
    auto const refusal = gQueue.begin(limits, resolved, "delete");
    if (refusal != EditRefusal::None) return refusal;
    gTarget = target;
    clearPlan();
    gAfterBlock = air;
    return EditRefusal::None;
}

EditRefusal beginPaste(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    std::vector<PasteCell> const& sourceCells,
    BlockPos3 size,
    int quarterTurns,
    int mirror,
    BlockPos3 origin
) {
    std::lock_guard lock(gMutex);
    auto const plan = planPasteCells(sourceCells, size, quarterTurns, mirror, origin);
    auto resolved = request;
    resolved.box = plan.destination;
    resolved.patternResolved = plan.valid;
    auto const refusal = gQueue.begin(limits, resolved, "paste");
    if (refusal != EditRefusal::None) return refusal;
    gTarget = target;
    clearPlan();
    for (std::size_t i = 0; i < plan.destinationCells.size(); ++i) {
        auto const& destination = plan.destinationCells[i];
        gPasteMap.emplace(
            std::make_pair(destination.x, std::make_pair(destination.y, destination.z)),
            sourceCells[i].block);
    }
    return EditRefusal::None;
}

EditRefusal beginGridPaste(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    std::vector<PasteCell> const& sourceCells,
    BlockPos3 size,
    int quarterTurns,
    int mirror,
    BlockPos3 origin,
    BlockPos3 spacing,
    BlockPos3 counts
) {
    std::lock_guard lock(gMutex);
    auto const plans = planGridPasteCells(
        sourceCells, size, quarterTurns, mirror, origin, spacing, counts);
    if (plans.empty()) {
        // The planner refuses an overlapping spacing, a zero count and an
        // excessive total. Report it as an invalid pattern rather than as a
        // generic failure, so the caller can tell the user what to change.
        return EditRefusal::InvalidPattern;
    }
    // The whole grid is ONE operation: its admission box is the union of every
    // copy, so the cell budget and the world fence see the real footprint.
    RegionBox unionBox = plans.front().destination;
    for (auto const& plan : plans) {
        unionBox.min.x = std::min(unionBox.min.x, plan.destination.min.x);
        unionBox.min.y = std::min(unionBox.min.y, plan.destination.min.y);
        unionBox.min.z = std::min(unionBox.min.z, plan.destination.min.z);
        unionBox.max.x = std::max(unionBox.max.x, plan.destination.max.x);
        unionBox.max.y = std::max(unionBox.max.y, plan.destination.max.y);
        unionBox.max.z = std::max(unionBox.max.z, plan.destination.max.z);
    }
    auto resolved = request;
    resolved.box = unionBox;
    resolved.patternResolved = true;
    auto const refusal = gQueue.begin(limits, resolved, "grid paste");
    if (refusal != EditRefusal::None) return refusal;
    gTarget = target;
    clearPlan();
    for (auto const& plan : plans) {
        for (std::size_t i = 0; i < plan.destinationCells.size(); ++i) {
            auto const& destination = plan.destinationCells[i];
            gPasteMap.emplace(
                std::make_pair(destination.x, std::make_pair(destination.y, destination.z)),
                sourceCells[i].block);
        }
    }
    return EditRefusal::None;
}

EditRefusal beginClone(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    RegionBox source,
    BlockPos3 destinationOrigin
) {
    std::lock_guard lock(gMutex);
    if (!source.valid()) return EditRefusal::EmptySelection;
    RegionBox const destination{
        destinationOrigin,
        {destinationOrigin.x + (source.max.x - source.min.x),
         destinationOrigin.y + (source.max.y - source.min.y),
         destinationOrigin.z + (source.max.z - source.min.z)}};
    // A clone that overwrote its own source would produce an unpredictable
    // result, so an overlapping destination is refused rather than guessed at.
    if (!moveIsSafe(source, destination)) return EditRefusal::NotOwner;
    auto resolved = request;
    resolved.box = destination;
    auto const refusal = gQueue.begin(limits, resolved, "clone");
    if (refusal != EditRefusal::None) return refusal;
    gTarget = target;
    clearPlan();
    gCloneSource = source;
    gCloneDestinationOrigin = destinationOrigin;
    return EditRefusal::None;
}

EditRefusal beginMove(
    EditLimits const& limits,
    EditRequest const& request,
    EditTarget target,
    RegionBox source,
    BlockPos3 destinationOrigin
) {
    std::lock_guard lock(gMutex);
    if (!source.valid()) return EditRefusal::EmptySelection;
    RegionBox const destination{
        destinationOrigin,
        {destinationOrigin.x + (source.max.x - source.min.x),
         destinationOrigin.y + (source.max.y - source.min.y),
         destinationOrigin.z + (source.max.z - source.min.z)}};
    if (!moveIsSafe(source, destination)) return EditRefusal::NotOwner;
    auto resolved = request;
    resolved.box = destination;
    auto const refusal = gQueue.begin(limits, resolved, "move");
    if (refusal != EditRefusal::None) return refusal;
    gTarget = target;
    clearPlan();
    gCloneSource = source;
    gCloneDestinationOrigin = destinationOrigin;
    // The source clear is armed by tick() only after the copy completed.
    gPendingMoveClear.reset();
    return EditRefusal::None;
}

void cancel() {
    std::lock_guard lock(gMutex);
    gQueue.cancel();
}

EditProgress progress() {
    std::lock_guard lock(gMutex);
    return gQueue.progress();
}

bool canUndo() {
    std::lock_guard lock(gMutex);
    return gQueue.canUndo();
}

bool undoLast() {
    std::lock_guard lock(gMutex);
    return gQueue.undoLast(restoreEntry);
}

void reset() {
    std::lock_guard lock(gMutex);
    gQueue.reset();
    gResolved.clear();
    clearPlan();
    gPendingMoveClear.reset();
}

} // namespace lholo::worldedit
