#include "structure/capture/StructureCapture.h"
#include "plugin/LHolo.h"
#include "ll/api/mod/NativeMod.h"
#include "resourcepacks/WorldPackReloadState.h"

#include "i18n/Message.h"
#include "structure/capture/McstructureExporter.h"
#include "structure/capture/CaptureBounds.h"
#include "structure/capture/CaptureRequests.h"
#include "structure/capture/CaptureChunkLayout.h"
#include "structure/capture/ChunkStructureMerger.h"
#include "structure/capture/BedrockStructureCapture.h"
#include <chrono>
#include <thread>
#include <stdexcept>
#include <utility>
#include "projection/core/ProjectionCoordinateBounds.h"
#include "app/ListenerRetirement.h"
#include "ll/api/service/Bedrock.h"
#include "mc/client/game/ClientInstance.h"
#include <Windows.h>

#include <algorithm>
#include <mutex>

#include "mc/client/player/LocalPlayer.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/LevelListener.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/levelgen/structure/BoundingBox.h"
#include "mc/world/level/levelgen/structure/StructureTemplate.h"
#include "mc/deps/core/math/Vec3.h"

namespace lholo::structure::capture {
namespace {

std::mutex    gMutex;
std::mutex    gLifecycleMutex;
detail::CaptureRequests gRequests;
Draft         gDraft;
i18n::Message gStatus{i18n::TextKey::CaptureStatusNeedTwoPoints};
Level*        gLevel{};
Dimension*    gDimension{};
std::uint64_t gRevision{};
structure::detail::ClientViewState gClientView;

// Owned exclusively by the lifecycle/tick thread. UI only invalidates the
// request revision; it cannot destroy a session while the game is capturing.
struct ChunkCaptureJob {
    detail::CaptureRequests::Export request;
    std::uint64_t revision;
    CaptureChunkGrid grid;
    ChunkStructureMerger merger;
    std::chrono::steady_clock::time_point nextProbe{};
    ChunkCaptureJob(detail::CaptureRequests::Export r, std::uint64_t rev, Bounds bounds, std::array<int,3> size)
        : request(std::move(r)), revision(rev), grid(bounds,size), merger(bounds,size,false) {}
};
std::optional<ChunkCaptureJob> gChunkCapture;

BlockPos toBlockPos(Point const& p) { return {p.x,p.y,p.z}; }

bool jobCurrent(ChunkCaptureJob const& job) {
    std::lock_guard lock(gMutex);
    return gRequests.session() == job.request.session && gRevision == job.revision;
}

void jobStatus(ChunkCaptureJob const& job, i18n::Message message) {
    std::lock_guard lock(gMutex);
    if (gRequests.session() == job.request.session && gRevision == job.revision)
        gStatus = std::move(message);
}

void resetLocked();

// Capture works even without an active projection. Its own level listener
// invalidates cached value state and queued UI requests before world destruction.
class CaptureLevelListener final : public LevelListener {
public:
    void onLevelDestruction(std::string const&) override {
        resourcepacks::state().invalidate();
        std::lock_guard lifecycleLock(gLifecycleMutex);
        gChunkCapture.reset();
        std::lock_guard lock(gMutex);
        gLevel = nullptr;
        gDimension = nullptr;
        gClientView.invalidate();
        resetLocked();
    }
};
CaptureLevelListener gLevelListener;

struct ClientContext {
    LocalPlayer* player{};
    Level*       level{};
    Dimension*   dimension{};
};

ClientContext currentContext(LocalPlayer& player) {
    return {&player, &player.getLevel(), &player.getDimension()};
}

void resetLocked() {
    gRequests.resetSession();
    gDraft = {};
    gStatus = i18n::Message{i18n::TextKey::CaptureStatusNeedTwoPoints};
    ++gRevision;
}

void syncContextLocked(ClientContext const& context) {
    if (!context.player) {
        if (gLevel || gDimension || gDraft.first || gDraft.second) resetLocked();
        gLevel = nullptr;
        gDimension = nullptr;
        return;
    }
    if (gLevel && (gLevel != context.level || gDimension != context.dimension)) resetLocked();
    gLevel = context.level;
    gDimension = context.dimension;
}

Bounds normalizedBounds(Draft const& draft) {
    auto const& first = *draft.first;
    auto const& second = *draft.second;
    return {
        {std::min(first.x, second.x), std::min(first.y, second.y), std::min(first.z, second.z)},
        {std::max(first.x, second.x), std::max(first.y, second.y), std::max(first.z, second.z)}
    };
}

void setStatus(i18n::Message const& status) {
    std::lock_guard lock(gMutex);
    gStatus = status;
}

} // namespace

Snapshot getSnapshot() {
    std::lock_guard lock(gMutex);
    return {gDraft, gLevel != nullptr, i18n::format(gStatus), gRevision};
}

std::optional<Bounds> getBounds() {
    std::lock_guard lock(gMutex);
    if (!gLevel || !gDraft.first || !gDraft.second) return std::nullopt;
    if (!detail::captureBoundsSupported(*gDraft.first, *gDraft.second)) return std::nullopt;
    return normalizedBounds(gDraft);
}

bool publishMenuRouteIfCurrent(std::optional<structure::detail::ClientViewSnapshot> const& expected,
    std::function<bool(std::optional<structure::detail::ClientViewSnapshot> const&)> const& publish) {
    std::lock_guard lock(gMutex);
    auto const current=gClientView.snapshot();
    if(current.has_value()!=expected.has_value() || (current && current->worldEpoch!=expected->worldEpoch))return false;
    return publish(current);
}

void updateDraft(Draft const& draft, std::uint64_t revision) {
    std::lock_guard lock(gMutex);
    if (!gLevel || revision != gRevision) return;
    if (gDraft == draft) return;
    gDraft = draft;
    if (gDraft.first && gDraft.second) {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusSelectionReady};
    } else if (gDraft.first || gDraft.second) {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusNeedOtherPoint};
    } else {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusNeedTwoPoints};
    }
    ++gRevision;
}

void setPointFromPlayer(PointSlot slot, std::uint64_t revision) {
    std::lock_guard lock(gMutex);
    if (!gLevel) {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusNoWorld};
        return;
    }
    if (revision != gRevision) {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusSelectionChanged};
        return;
    }
    gRequests.requestPoint(slot);
}

std::optional<structure::detail::ClientViewSnapshot> getClientViewSnapshot() {
    std::lock_guard lock(gMutex);
    return gClientView.snapshot();
}

void exportStructure(Draft const& draft, std::filesystem::path const& output, std::uint64_t revision) {
    std::lock_guard lock(gMutex);
    if (!gLevel) {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusNoWorld};
        return;
    }
    if (draft.mode != CaptureMode::Client) {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusSingleplayerUnsupported};
        return;
    }
    if (!draft.first || !draft.second) {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusNeedBothPoints};
        return;
    }
    if (revision != gRevision) {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusSelectionChanged};
        return;
    }
    if (!detail::captureBoundsSupported(*draft.first, *draft.second)) {
        gStatus = i18n::Message{i18n::TextKey::CaptureStatusBoundsInvalid};
        return;
    }
    gRequests.requestExport(draft, output);
    if (gDraft != draft) { gDraft = draft; ++gRevision; }
    gStatus = i18n::Message{i18n::TextKey::CaptureStatusExportQueued};
}

void tick(LocalPlayer& player) {
    // The native player is borrowed only for the duration of its own tick.
    // Lifecycle -> value-state is also the destruction/shutdown lock order.
    std::lock_guard lifecycleLock(gLifecycleMutex);
    auto const context = currentContext(player);
    Level* previous{};
    {
        std::lock_guard lock(gMutex);
        previous = gLevel;
    }
    if (previous != context.level) {
        app::detachAndRetireListener(previous,
            [](Level& level) { level.removeListener(gLevelListener); },
            [] {
                std::lock_guard lock(gMutex);
                gLevel = nullptr;
                gDimension = nullptr;
                gClientView.invalidate();
                resetLocked();
            });
        context.level->addListener(gLevelListener);
    }

    std::optional<detail::CaptureRequests::Export> request;
    std::uint64_t requestRevision{};
    // Native queries stay in the owning player's tick. Immediate text focus
    // is tracked by HID callbacks, independently of this copied tick state.
    auto const client=ll::service::getClientInstance();
    bool const gameplayInputEnabled=client && client->getLocalPlayer()==&player
        && client->isInGameInputEnabled();
    bool const gameplayHudScreen=client && client->getLocalPlayer()==&player
        && ::lholo::structure::detail::isGameplayHudScreen(client->getTopScreenName());
    auto const sampledAtMillis=GetTickCount64();
    {
        std::lock_guard lock(gMutex);
        syncContextLocked(context);
        auto const forward = player.getViewVector(1.0f);
        auto const feet=player.getFeetPos();
        auto const anchorCell=projection::detail::checkedBlockCell(
            {feet.x,feet.y,feet.z},1);
        std::optional<std::array<int,3>> anchor;
        if(anchorCell)anchor=std::array<int,3>{
            (*anchorCell)[0],(*anchorCell)[1]-1,(*anchorCell)[2]};
        gClientView.publish(context.level, context.dimension, player.getRotation().y,
            {forward.x, forward.y, forward.z},gameplayInputEnabled,sampledAtMillis,anchor,gameplayHudScreen);
        auto const points = gRequests.takePoints();
        if (points) {
            auto const position = player.getFeetPos();
            auto const cell = projection::detail::checkedBlockCell({position.x, position.y, position.z}, 1);
            if (!cell) {
                gStatus = i18n::Message{i18n::TextKey::CaptureStatusBoundsInvalid};
            } else {
                Point const point{(*cell)[0], (*cell)[1], (*cell)[2]};
                if (points & 1u) gDraft.first = point;
                if (points & 2u) gDraft.second = point;
                gStatus = i18n::Message{points & 2u ? i18n::TextKey::CaptureStatusPoint2Recorded
                                                 : i18n::TextKey::CaptureStatusPoint1Recorded};
                ++gRevision;
            }
        }
        request = gRequests.takeExport();
        if (request && request->draft != gDraft) {
            request.reset();
            gStatus = i18n::Message{i18n::TextKey::CaptureStatusSelectionChanged};
        }
        requestRevision = gRevision;
    }
    if (gChunkCapture && (!jobCurrent(*gChunkCapture) || request)) gChunkCapture.reset();
    auto& region = player.getDimensionBlockSource();

    // A new export supersedes an old one; selection edits, world/dimension
    // changes or Clear invalidate its revision. One chunk per tick, no
    // world access from a worker. Do not publish a partial file.
    if (request) {
        auto const& draft = request->draft;
        auto status = [&](i18n::TextKey key) {
            std::lock_guard lock(gMutex);
            if (gRequests.session() == request->session && gRevision == requestRevision)
                gStatus = i18n::Message{key};
        };
        if (!draft.first || !draft.second || !detail::captureBoundsSupported(*draft.first, *draft.second)) {
            status(i18n::TextKey::CaptureStatusBoundsInvalid);
            return;
        }
        auto const bounds = normalizedBounds(draft);
        auto const min = toBlockPos(bounds.min);
        auto const max = toBlockPos(bounds.max);
        if (region.mOwnerThreadID.get() != std::this_thread::get_id()) {
            status(i18n::TextKey::CaptureStatusTemplateFailed);
            return;
        }
        if (bounds.min.y < region.getMinHeight() || bounds.max.y >= region.getMaxHeight()) {
            status(i18n::TextKey::CaptureStatusBoundsInvalid);
            return;
        }
        try {
            auto const dims = detail::captureSize(bounds.min, bounds.max);
            std::array<int,3> size{static_cast<int>(dims[0]),static_cast<int>(dims[1]),static_cast<int>(dims[2])};
            // Keep the old entity-enabled export route. Split captures are
            // block/block-entity only; never silently omit requested entities.
            bool const singleChunk = captureChunkCoordinate(min.x) == captureChunkCoordinate(max.x)
                && captureChunkCoordinate(min.z) == captureChunkCoordinate(max.z);
            if (draft.includeEntities || singleChunk) {
                if (clientCaptureBlocksReady(region,min,max)) {
                    auto structure = captureBedrockStructure(region,min,{size[0],size[1],size[2]},draft.includeEntities);
                    status(structure && exportMcstructure(*structure,request->output)
                        ? i18n::TextKey::CaptureStatusExported : i18n::TextKey::CaptureStatusWriteFailed);
                    return;
                }
                if (draft.includeEntities) {
                    status(i18n::TextKey::CaptureStatusRegionNotLoaded);
                    return;
                }
            }
            gChunkCapture.emplace(std::move(*request),requestRevision,bounds,size);
        } catch (...) {
            status(i18n::TextKey::CaptureStatusExportFailed);
            throw;
        }
    }

    if (!gChunkCapture) return;
    auto& job = *gChunkCapture;
    if (!jobCurrent(job)) { gChunkCapture.reset(); return; }
    if (region.mOwnerThreadID.get() != std::this_thread::get_id()) {
        jobStatus(job,{i18n::TextKey::CaptureStatusTemplateFailed});
        gChunkCapture.reset();
        return;
    }
    auto const now = std::chrono::steady_clock::now();
    if (now < job.nextProbe) return;
    try {
        auto const feet = player.getFeetPos();
        auto const cell = projection::detail::checkedBlockCell({feet.x,feet.y,feet.z},1);
        if (!cell) { job.nextProbe = now + std::chrono::milliseconds{200}; return; }
        bool captured = false;
        for (auto const& slice : job.grid.candidatesNear((*cell)[0],(*cell)[2],8)) {
            auto const min = toBlockPos(slice.min);
            if (!clientCaptureBlocksReady(region,min,toBlockPos(slice.max))) continue;
            auto part = captureBedrockStructure(region,min,
                {slice.partSize[0],slice.partSize[1],slice.partSize[2]},false);
            auto nbt = part ? part->save() : nullptr;
            if (!nbt) throw std::runtime_error("Failed to serialize captured chunk");
            job.merger.merge(*nbt,slice.min,slice.partSize);
            job.grid.markCaptured(slice.id);
            captured = true;
            break;
        }
        if (!jobCurrent(job)) { gChunkCapture.reset(); return; }
        if (job.grid.complete()) {
            StructureTemplate result{"lholo:client_export",region.getLevel().getUnknownBlockTypeRegistry()};
            auto const ok = result.load(job.merger.assembled()) && exportMcstructure(result,job.request.output);
            jobStatus(job,{ok ? i18n::TextKey::CaptureStatusExported : i18n::TextKey::CaptureStatusWriteFailed});
            gChunkCapture.reset();
        } else {
            jobStatus(job,{i18n::TextKey::CaptureStatusChunkProgress,
                {std::to_string(job.grid.done),std::to_string(job.grid.total())}});
            if (!captured) job.nextProbe = now + std::chrono::milliseconds{200};
        }
    } catch (...) {
        jobStatus(job,{i18n::TextKey::CaptureStatusExportFailed});
        gChunkCapture.reset();
        throw;
    }
}

void clear() {
    std::lock_guard lock(gMutex);
    resetLocked();
}

void shutdown() {
    std::lock_guard lifecycleLock(gLifecycleMutex);
    gChunkCapture.reset();
    Level* previous{};
    {
        std::lock_guard lock(gMutex);
        previous = gLevel;
    }
    auto retire = [] {
        std::lock_guard lock(gMutex);
        gLevel = nullptr;
        gDimension = nullptr;
        gClientView.invalidate();
        resetLocked();
    };
    if (previous) {
        app::detachAndRetireListener(previous,
            [](Level& level) { level.removeListener(gLevelListener); }, retire);
    } else {
        retire();
    }
}

} // namespace lholo::structure::capture
