// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "structure/StructureLoader.h"
#include "app/ScopeExit.h"
#include "app/FutureResult.h"
#include "app/NativeCallbackBoundary.h"

#include "i18n/Message.h"
#include "input/ViewMoveBasis.h"
#include "settings/SettingsStore.h"
#include "structure/MaterialTracker.h"
#include "structure/ClientOnlyGrab.h"
#include "structure/formats/StructureFormatLoaders.h"
#include "structure/formats/RegionMergePlan.h"
#include "structure/StructureSession.h"
#include "structure/AutoLayer.h"
#include "structure/ProjectionEditRuntime.h"
#include "worldedit/WorldEditRuntime.h"
#include "structure/SchematicRuntime.h"
#include "structure/LoadIntent.h"
#include "structure/SourceOriginLoadAnchor.h"
#include "structure/StructurePaths.h"
#include "structure/StructureUiState.h"
#include "overlay/CompanionBridge.h"
#include "ui/HudSummaryPolicy.h"
#include "ui/VerifierHudConsistency.h"
#include "ui/PresentationText.h"
#include "ui/HotkeyFormat.h"
#include "ui/MenuController.h"
#include "structure/capture/StructureCapture.h"
#include "structure/java_to_bedrock/JavaToBedrock.h"
#include "ui/FileDialog.h"
#include "ui/FluentTheme.h"
#include "ui/LHoloMenu.h"
#include "ui/MenuWidgets.h"
#include "place/PlaceHelper.h"
#include "place/FastPlacementSession.h"
#include "plugin/LHolo.h"
#include "projection/Projection.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <future>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <variant>
#include <vector>
#include <nlohmann/json.hpp>

#include <Windows.h>

#include "ll/api/mod/NativeMod.h"
#include "imgui.h"
#include "ui/RadialMenu.h"

namespace lholo::structure {
namespace {

constexpr std::size_t kGuiHotkeyIndex = input::hotkeyIndex(input::HotkeyId::Gui);
constexpr std::size_t kLayerIncreaseHotkeyIndex = input::hotkeyIndex(input::HotkeyId::LayerIncrease);
constexpr std::size_t kLayerDecreaseHotkeyIndex = input::hotkeyIndex(input::HotkeyId::LayerDecrease);
constexpr std::size_t kLoadProjectionHotkeyIndex = input::hotkeyIndex(input::HotkeyId::LoadProjection);
constexpr std::size_t kCloseProjectionHotkeyIndex = input::hotkeyIndex(input::HotkeyId::CloseProjection);
constexpr std::size_t kToggleManualPlacementHotkeyIndex
    = input::hotkeyIndex(input::HotkeyId::ToggleManualPlacement);
constexpr std::size_t kToggleEasyPlaceHotkeyIndex
    = input::hotkeyIndex(input::HotkeyId::ToggleEasyPlace);
constexpr std::size_t kToggleRangePlaceHotkeyIndex
    = input::hotkeyIndex(input::HotkeyId::ToggleRangePlace);
constexpr std::size_t kToggleEasyPlaceMultiHotkeyIndex
    = input::hotkeyIndex(input::HotkeyId::ToggleEasyPlaceMulti);

constexpr auto kRadialSlot = input::hotkeyIndex(input::HotkeyId::Radial);
std::atomic_uint radialKey{};
std::atomic<HWND> radialWindow{};
std::atomic_uint64_t radialEpoch{};
std::atomic<input::RadialAction> pendingRadial{};
LayerDisplayMode previousLayerMode = LayerDisplayMode::UpToCurrent;

int radialSelection(HWND window) {
    POINT p{};
    RECT bounds{};
    if (!window || GetForegroundWindow() != window || !GetCursorPos(&p)
        || !ScreenToClient(window, &p) || !GetClientRect(window, &bounds) || !PtInRect(&bounds, p)) return -1;
    return input::radialSector(p.x - bounds.right*.5f, p.y - bounds.bottom*.5f,
        input::radialDeadZone(bounds.right,bounds.bottom));
}

constexpr float kActionHintVerticalScreenRatio = 0.80f;
// Background alpha shared by the projection HUD, the material HUD and the
// transient action hint. The three on-screen bars deliberately share one
// value so they read as a single overlay instead of three separate widgets;
// the hint starts from this value and fades out from there.
constexpr float kOverlayWindowBgAlpha = 0.68f;
auto& logger() {
    return LHolo::getInstance().getSelf().getLogger();
}

bool hudContextAvailable() {
    return detail::hudScreenAvailable(capture::getClientViewSnapshot(),GetTickCount64())
        && !projection::isDimensionSuspended()
        && detail::StructureSession::getInstance().visible();
}

auto& uiState() {
    return detail::StructureUiState::getInstance();
}

std::filesystem::path settingsPath() {
    return LHolo::getInstance().getSelf().getConfigDir() / "config.json";
}

unsigned int currentHotkeyModifiers() {
    return uiState().currentHotkeyModifiers();
}

enum class PendingStructureLoadMode : std::uint8_t {
    Normal,
    NormalAtSourceOrigin,
    Restore,
};

struct PreparedStructureLoadResult {
    std::shared_ptr<detail::PreparedStructureLoad> prepared;
    std::string                                    error;
};

struct PendingStructureLoad {
    PendingStructureLoadMode            mode{PendingStructureLoadMode::Normal};
    std::string                         path;
    detail::SavedProjectionSnapshot     saved;
    ProjectionRequestStamp             request;
    std::future<PreparedStructureLoadResult> future;
    std::chrono::steady_clock::time_point started;
    std::uint64_t                       sourceWorldEpoch{};
    bool                                hasSourceWorld{};
    std::optional<std::array<int,3>>    requestAnchor;
    std::uint64_t                       ticket{};
};

// Only the Present owner (or shutdown after callback drain) accesses futures.
// The latest queued async request replaces earlier queued requests without
// joining the running parse on the frame thread or creating unbounded jobs.
std::optional<PendingStructureLoad> gPendingStructureLoad;
std::optional<PendingStructureLoad> gQueuedStructureLoad;
detail::LoadIntent gLoadIntent;

// One native source in one world/dimension. An .lholo manifest may change when
// ANY child .mcstructure changes; validate all child stamps before a cache hit.
struct SourceFileStamp {
    std::filesystem::path path;
    std::uintmax_t size{};
    std::filesystem::file_time_type modified{};
};
std::optional<std::vector<SourceFileStamp>> sourceStamps(std::filesystem::path const& path) {
    try {
        std::vector<std::filesystem::path> paths{std::filesystem::weakly_canonical(path)};
        if(path.extension()==L".lholo"){
            if(std::filesystem::file_size(path)>4*1024*1024)return {};
            std::ifstream in(path,std::ios::binary);
            if(!in)return {};
            auto const j=nlohmann::json::parse(in,nullptr,false);
            if(j.is_discarded() || !j.is_object() || !j.contains("regions")
               || !j["regions"].is_array() || j["regions"].size()>64)return {};
            auto const base=std::filesystem::weakly_canonical(path.parent_path());
            for(auto const& r:j["regions"]){
                if(!r.is_object() || !r.contains("file") || !r["file"].is_string())return {};
                auto const name=r["file"].get<std::string>();
                if(name.empty() || name.size()>240)return {};
                auto const child=std::filesystem::weakly_canonical(base/detail::pathFromUtf8(name));
                auto const rel=child.lexically_relative(base);
                if(rel.empty() || rel.is_absolute() || *rel.begin()==L"..")return {};
                paths.push_back(child);
            }
        }
        std::vector<SourceFileStamp> stamps;
        stamps.reserve(paths.size());
        for(auto const& file:paths){
            if(!std::filesystem::is_regular_file(file))return {};
            stamps.push_back({file,std::filesystem::file_size(file),std::filesystem::last_write_time(file)});
        }
        return stamps;
    }catch(...){return {};}
}
bool sourceStampsCurrent(std::vector<SourceFileStamp> const& stamps) {
    try{
        for(auto const& f:stamps)
            if(!std::filesystem::is_regular_file(f.path)
               || std::filesystem::file_size(f.path)!=f.size
               || std::filesystem::last_write_time(f.path)!=f.modified)return false;
        return !stamps.empty();
    }catch(...){return false;}
}
struct RegionSourceCache {
    std::filesystem::path path;
    std::uint64_t worldEpoch{};
    int dimension{};
    std::vector<SourceFileStamp> stamps;
    std::shared_ptr<LoadedStructure const> source;
};
std::optional<RegionSourceCache> gRegionSourceCache;
std::shared_ptr<LoadedStructure const> lookupCachedSource(
    std::filesystem::path const& path,std::uint64_t epoch,int dimension){
    if(!gRegionSourceCache)return {};
    auto const& c=*gRegionSourceCache;
    if(c.worldEpoch!=epoch || c.dimension!=dimension || c.path!=path ||
       !sourceStampsCurrent(c.stamps)){
        gRegionSourceCache.reset();
        return {};
    }
    return c.source;
}


bool commitNormalStructureLoad(
    std::shared_ptr<LoadedStructure> loaded,
    std::string const&               pathText,
    ProjectionRequestStamp           request,
    std::optional<std::array<int,3>> requestedAnchor = std::nullopt,
    bool                             useSourceWorldOrigin = false
) {
    auto& session = detail::StructureSession::getInstance();
    // Pick the final anchor before calling replaceLoaded(). A two-step
    // foot -> source move would build the entire large projection twice.
    auto const anchor=detail::selectInitialLoadAnchor(
        useSourceWorldOrigin, requestedAnchor, loaded->sourceWorldOrigin);
    if(useSourceWorldOrigin && !anchor){
        std::string const reason="No valid structure_world_origin in the selected structure.";
        session.setStatus(i18n::Message{i18n::TextKey::StatusLoadFailed, {reason}});
        logger().warn("Direct source-origin load refused for {}: {}",pathText,reason);
        return false;
    }
    // A deliberate fresh load supersedes any previously cached source.
    gRegionSourceCache.reset();
    auto const renderBlocks = loaded->renderBlocks.size();
    auto const status = makeLoadedStatusMessage(*loaded);
    projection::cancelNextStructureAnchorRequest();
    if(anchor){
        auto const& p=*anchor;
        projection::requestNextStructureAnchor(p[0],p[1],p[2]);
    }
    session.resetTransform();
    session.replaceLoaded(std::move(loaded), pathText, status, request);
    // Bind the edit overlay to the newly published generation. A previous
    // overlay was already dropped by clearProjectionSession().
    edit::bindToLoaded();
    detail::invalidateMaterialList();
    saveSettings();
    logger().info("Loaded structure {}: {} renderable blocks at {} anchor",
        pathText, renderBlocks, useSourceWorldOrigin?"source-origin":"current");
    return true;
}

void commitRestoredStructureLoad(
    std::shared_ptr<LoadedStructure> loaded,
    detail::SavedProjectionSnapshot const& saved,
    ProjectionRequestStamp                request
) {
    // Retain one unfiltered native source for subsequent region toggles.
    // This avoids repeated disk/NBT decode and Minecraft block conversion.
    // Filtered generations borrow the immutable source arrays; the effective
    // cells continue to feed the SAME renderer, verifier and EasyPlace view.
    if(!loaded->sourceBacking && loaded->sourceRegions.size()>1 &&
       loaded->sourceRegions.size()==loaded->regionRenderBlocks.size()){
        auto const view=capture::getClientViewSnapshot();
        auto const snapshot=schematic::snapshot();
        if(view && snapshot.worldAvailable){
            if(auto stamps=sourceStamps(loaded->sourcePath)){
                // For the common disjoint 25-tile composite, retain only one
                // global block list plus a byte-per-block owner index, instead
                // of keeping an entire duplicate set of region block vectors.
                // Any overlap, missing cell or count mismatch keeps the exact
                // original multi-region representation.
                if(detail::disjointRegionBounds(loaded->sourceRegions) &&
                   loaded->sourceRegions.size()<=255) {
                    std::size_t sourceCells{};
                    for(auto const& cells:loaded->regionRenderBlocks)
                        sourceCells+=cells.size();
                    if(sourceCells==loaded->renderBlocks.size()) {
                        auto owners=detail::makeDisjointRegionOwners(
                            loaded->sourceRegions,loaded->renderBlocks);
                        if(owners.size()==loaded->renderBlocks.size()) {
                            loaded->disjointSourceOwners=std::move(owners);
                            std::vector<std::vector<LoadedStructure::RenderBlock>>{}
                                .swap(loaded->regionRenderBlocks);
                            logger().info(
                                "Compacted disjoint region source: {} owner bytes, {} blocks",
                                loaded->disjointSourceOwners.size(),sourceCells);
                        }
                    }
                }
                auto source=std::shared_ptr<LoadedStructure const>{loaded};
                auto filtered=detail::makeCachedRegionView(source);
                gRegionSourceCache=RegionSourceCache{
                    loaded->sourcePath,view->worldEpoch,snapshot.dimension,
                    std::move(*stamps),std::move(source)};
                loaded=std::move(filtered);
            }
        }
    }
    auto const wasCached=static_cast<bool>(loaded->sourceBacking);
    auto const filterStarted=std::chrono::steady_clock::now();
    schematic::filterRegionsForActivation(*loaded,request);
    auto const filteredMs=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now()-filterStarted).count();
    logger().info("Region activation source-cache={} filtered={}ms active-regions={} blocks={}",
        wasCached,filteredMs,loaded->regions.size(),loaded->renderBlocks.size());
    auto& session = detail::StructureSession::getInstance();
    session.setRotation(saved.transform.rotation);
    session.setMirror(std::clamp(saved.transform.mirror, 0, 2));
    session.setOffsetX(saved.transform.offsetX);
    session.setOffsetY(saved.transform.offsetY);
    session.setOffsetZ(saved.transform.offsetZ);
    session.setLayerDisplayMode(saved.transform.layerDisplayMode);
    session.setDisplayLayer(saved.transform.displayLayer);
    session.setLayerAxis(saved.transform.layerAxis);
    session.setVisible(saved.transform.visible); session.setCountExtras(saved.transform.countExtras);
    projection::requestNextStructureAnchor(
        saved.anchorX, saved.anchorY, saved.anchorZ
    );
    session.replaceLoaded(
        std::move(loaded),
        saved.structurePath,
        i18n::Message{i18n::TextKey::StatusRestoredPending},
        request
    );
    edit::bindToLoaded();
    detail::invalidateMaterialList();
    logger().info(
        "Restoring projection {} at ({}, {}, {})",
        saved.structurePath,
        saved.anchorX,
        saved.anchorY,
        saved.anchorZ
    );
}

bool launchPreparedStructureLoad(PendingStructureLoad pending) {
    auto const request=pending.request;bool launched{};
    app::ScopeExit retireFailed([&]() noexcept {if(!launched)schematic::failProjectionRequest(request);});
    auto path = detail::pathFromUtf8(pending.path);
    try {
        pending.future = std::async(
        std::launch::async,
        [path = std::move(path)]() mutable {
            PreparedStructureLoadResult result;
            try {
                result.prepared = detail::prepareStructureFile(path, result.error);
            } catch (std::exception const& exception) {
                result.error = exception.what();
            } catch (...) {
                result.error = "结构后台预解析发生未知异常";
            }
            return result;
        }
        );
    } catch (std::exception const& exception) {
        auto const message = pending.mode == PendingStructureLoadMode::Restore
            ? i18n::Message{i18n::TextKey::StatusRestoreFailed, {exception.what()}}
            : i18n::Message{i18n::TextKey::StatusLoadFailed, {exception.what()}};
        gLoadIntent.applyIfCurrent(pending.ticket, [&] {
            detail::StructureSession::getInstance().setStatus(message);
        });
        logger().error("Could not start background structure load {}: {}", pending.path, exception.what());
        return false;
    }
    gPendingStructureLoad.emplace(std::move(pending));
    launched=true;
    logger().info("Preparing structure asynchronously: {}", gPendingStructureLoad->path);
    return true;
}

bool startPreparedStructureLoad(
    PendingStructureLoadMode mode,
    std::string pathText,
    std::uint64_t ticket,
    detail::SavedProjectionSnapshot const& saved = {},
    ProjectionRequestStamp request = {}
) {
    PendingStructureLoad pending;
    pending.mode = mode;
    pending.path = std::move(pathText);
    pending.ticket = ticket;
    pending.saved = saved;
    pending.request = request;
    pending.started = std::chrono::steady_clock::now();
    if (auto const view = capture::getClientViewSnapshot()) {
        pending.sourceWorldEpoch = view->worldEpoch;
        pending.hasSourceWorld = true;
        pending.requestAnchor = view->projectionAnchor;
    }
    if (gPendingStructureLoad) {
        logger().info("Queued latest structure load: {}", pending.path);
        gQueuedStructureLoad.emplace(std::move(pending));
    } else {
        return launchPreparedStructureLoad(std::move(pending));
    }
    return true;
}

void processCompletedStructureLoad() {
    if (!gPendingStructureLoad) return;
    if (gPendingStructureLoad->future.wait_for(std::chrono::milliseconds{0})
        != std::future_status::ready) {
        return;
    }

    // get() consumes the future even when it throws. Retire the slot before
    // fallible error/status formatting, preserving admission of the next job.
    auto pending = app::takePendingValue(gPendingStructureLoad);
    bool committed{};
    app::ScopeExit retireFailed([&]() noexcept {if(!committed)schematic::failProjectionRequest(pending.request);});
    auto const mode = pending.mode;
    auto const& path = pending.path;
    auto const& saved = pending.saved;
    auto const started = pending.started;
    auto const sourceWorldEpoch = pending.sourceWorldEpoch;
    auto const hasSourceWorld = pending.hasSourceWorld;
    auto const ticket = pending.ticket;

    PreparedStructureLoadResult preparedResult;
    try {
        preparedResult = pending.future.get();
    } catch (std::exception const& exception) {
        preparedResult.error = exception.what();
    } catch (...) {
        preparedResult.error = "结构后台预解析发生未知异常";
    }
    if (!gLoadIntent.current(ticket)) return;

    // A prepared NBT tree is world-independent, but palette finalization is
    // not. Never resolve an old-world request against a newly joined world or
    // a different dimension.
    if (hasSourceWorld) {
        auto const view = capture::getClientViewSnapshot();
        if (!view || view->worldEpoch != sourceWorldEpoch) {
            logger().info(
                "Discarded prepared structure {} because the world/dimension changed",
                path
            );
            return;
        }
    }

    auto& session = detail::StructureSession::getInstance();
    if (!preparedResult.prepared) {
        auto const message = mode == PendingStructureLoadMode::Restore
            ? i18n::Message{i18n::TextKey::StatusRestoreFailed, {preparedResult.error}}
            : i18n::Message{i18n::TextKey::StatusLoadFailed, {preparedResult.error}};
        gLoadIntent.applyIfCurrent(ticket, [&] { session.setStatus(std::move(message)); });
        logger().error("Could not prepare structure {}: {}", path, preparedResult.error);
        return;
    }

    auto const finalizeStarted = std::chrono::steady_clock::now();
    std::string error;
    auto loaded = detail::finalizePreparedStructureFile(
        std::move(preparedResult.prepared), error
    );
    auto const finalized = std::chrono::steady_clock::now();
    if (hasSourceWorld) {
        auto const view = capture::getClientViewSnapshot();
        if (!view || view->worldEpoch != sourceWorldEpoch) {
            logger().info("Discarded finalized structure {} because the world/dimension changed", path);
            return;
        }
    }
    if (!loaded) {
        auto const message = mode == PendingStructureLoadMode::Restore
            ? i18n::Message{i18n::TextKey::StatusRestoreFailed, {error}}
            : i18n::Message{i18n::TextKey::StatusLoadFailed, {error}};
        gLoadIntent.applyIfCurrent(ticket, [&] { session.setStatus(std::move(message)); });
        logger().error("Could not finalize structure {}: {}", path, error);
        return;
    }

    auto const prepareMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        finalizeStarted - started
    ).count();
    auto const finalizeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        finalized - finalizeStarted
    ).count();
    logger().info(
        "Structure staged load timings: background={}ms native-finalize={}ms",
        prepareMs,
        finalizeMs
    );

    gLoadIntent.applyIfCurrent(ticket, [&] {
        if (mode == PendingStructureLoadMode::Restore) {
            commitRestoredStructureLoad(std::move(loaded), saved, pending.request);
        } else {
            committed=commitNormalStructureLoad(
                std::move(loaded), path, pending.request, pending.requestAnchor,
                mode==PendingStructureLoadMode::NormalAtSourceOrigin);
            return;
        }
        committed=true;
    });
}

void processPreparedStructureLoad() {
    processCompletedStructureLoad();
    if (!gPendingStructureLoad && gQueuedStructureLoad) {
        auto queued = std::move(*gQueuedStructureLoad);
        gQueuedStructureLoad.reset();
        if (gLoadIntent.current(queued.ticket)) {
            launchPreparedStructureLoad(std::move(queued));
        }
    }
}

// Resolve one move hotkey into a world-space step and queue it. The direction
// uses the last game tick's copied view. Native player access from WndProc or
// Present would outlive an unowned borrow during world/player teardown.
bool queueViewRelativeMove(input::HotkeyId move) {
    auto const view = capture::getClientViewSnapshot();
    if (!view) return false;
    auto const step = input::viewRelativeMoveStep(move, view->yaw);
    if (!step.valid) return false;
    uiState().queueOffsetDelta(step.dx, step.dy, step.dz);
    return true;
}

} // namespace

void requestMaterialList() {
    detail::requestMaterialListRefresh();
}

void requestOpenGui() {
    if (radialKey.exchange(0)) return;
    auto const opening = uiState().toggleGuiVisible();
    if (opening) {
        uiState().setOpeningInputBlockFrames(3);
    } else {
        // Consume the release half of the key/click that closed the menu.
        // Without this, Minecraft receives an unmatched Esc or mouse-up after
        // the ImGui window has already disappeared.
        uiState().setBlockGameInputUntil(GetTickCount64() + 180);
    }
}

bool isGuiVisible() { return radialKey.load() || uiState().guiVisible(); }

bool isHotkeyCaptureActive() {
    return uiState().capturingHotkey().has_value();
}

bool isMouseHotkeyBound(unsigned int virtualKey) {
    if (virtualKey == 0) return false;
    if (isHotkeyCaptureActive()) return true;
    auto const modifiers = currentHotkeyModifiers();
    for (std::size_t index = 0; index < input::kHotkeyCount; ++index) {
        auto const hotkey = uiState().inputHotkey(index);
        if (hotkey.key == virtualKey && hotkey.modifiers == modifiers) return true;
    }
    return false;
}

bool shouldShowProjectedBlockName() {
    auto const hud = uiState().hud();
    return hud.enabled && hud.showProjectedBlockName;
}

bool isInputTransitionBlocked() {
    return GetTickCount64() <= uiState().blockGameInputUntil();
}

bool isMenuInputCaptured() {
    return isGuiVisible() || isInputTransitionBlocked();
}

static bool requestMenuRoute(input::MenuRoute route,bool allowDirectRoutes,std::uintptr_t gameWindow) {
    if(route<input::MenuRoute::Placed || route>input::MenuRoute::Materials)return false;
    auto const generation=uiState().menuRouteGeneration();
    auto const view=capture::getClientViewSnapshot();
    return capture::publishMenuRouteIfCurrent(view,[&](auto const& current){
        auto const now=GetTickCount64();
        bool const gameInput=current && now>=current->sampledAtMillis && now-current->sampledAtMillis<=250 && current->gameplayInputEnabled;
        input::DirectMenuInputContext const context{allowDirectRoutes && input::directMenuForegroundMatches(gameWindow,reinterpret_cast<std::uintptr_t>(GetForegroundWindow())),overlay::companion::isVisible(),isGuiVisible(),gameInput,
            uiState().uiInteractionBlocked(),uiState().nativeTextInputBlocked()};
        if(!input::directMenuInputAllowed(context))return false;
        return uiState().queueMenuRoute({route,generation,current?current->worldEpoch:0,gameWindow});
    });
}

bool handleGuiHotkeyKeyDown(unsigned int virtualKey, bool allowDirectRoutes,std::uintptr_t gameWindow) {
    auto const modifierKey = ui::isModifierKey(virtualKey);
    if (virtualKey == VK_CONTROL || virtualKey == VK_LCONTROL || virtualKey == VK_RCONTROL) {
        uiState().setControlHeld(true);
    } else if (virtualKey == VK_MENU || virtualKey == VK_LMENU || virtualKey == VK_RMENU) {
        uiState().setAltHeld(true);
    } else if (virtualKey == VK_SHIFT || virtualKey == VK_LSHIFT || virtualKey == VK_RSHIFT) {
        uiState().setShiftHeld(true);
    }

    // Praxis owns input while its menu is visible, including its shared HUD
    // binding editor. Keep modifier tracking above and key-up release active.
    if (overlay::companion::isVisible()) {
        uiState().stopHotkeyCapture();
        return false;
    }

    auto const captureIndex = uiState().capturingHotkey();
    if (captureIndex) {
        // F11 belongs to Minecraft's fullscreen toggle. Never capture or
        // consume it as a mod shortcut, including while rebinding controls.
        if (virtualKey == VK_F11) return false;
        if (virtualKey == VK_ESCAPE) {
            uiState().stopHotkeyCapture();
        } else if (virtualKey == VK_DELETE || virtualKey == VK_BACK) {
            uiState().clearHotkey(*captureIndex);
            uiState().stopHotkeyCapture();
            uiState().requestSettingsSave();
        } else if (!modifierKey) {
            auto const modifiers = currentHotkeyModifiers();
            uiState().bindCapturedHotkey(*captureIndex, virtualKey, modifiers);
            uiState().setIgnoreHotkeyUntil(GetTickCount64() + 250);
            uiState().requestSettingsSave();
        }
        return true;
    }

    // Observe modifier state but never consume a bare modifier outside capture.
    // The matching wheel or bound hotkey, not Alt itself, owns its action.
    if (modifierKey) return false;

    auto const modifiers = currentHotkeyModifiers();
    if (radialKey.load()) return virtualKey == radialKey.load();
    auto const guiHotkey = uiState().inputHotkey(kGuiHotkeyIndex);
    if (guiHotkey.key != 0 && virtualKey == guiHotkey.key
        && modifiers == guiHotkey.modifiers) {
        if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
            && uiState().tryPressHotkey(kGuiHotkeyIndex)) {
            requestOpenGui();
        }
        return true;
    }
    auto const now=GetTickCount64();
    auto const view=capture::getClientViewSnapshot();
    bool const gameInput=view && now>=view->sampledAtMillis
        && now-view->sampledAtMillis<=250 && view->gameplayInputEnabled;
    input::DirectMenuInputContext const directContext{
        allowDirectRoutes,false,isGuiVisible(),gameInput,
        uiState().uiInteractionBlocked(),uiState().nativeTextInputBlocked()};
    if(input::directMenuInputAllowed(directContext) && virtualKey!=VK_F11) {
        auto const binding = uiState().inputHotkey(kRadialSlot);
        if (!isGuiVisible() && gameInput && binding.key && binding.key == virtualKey
            && binding.modifiers == modifiers && !uiState().firstHotkeyConflict(kRadialSlot)
            && now >= uiState().ignoreHotkeyUntil()) {
            auto window = reinterpret_cast<HWND>(gameWindow);
            RECT bounds{};
            if (!window || GetForegroundWindow() != window || !GetClientRect(window, &bounds)) return false;
            if (!uiState().tryPressHotkey(kRadialSlot)) return true;
            POINT center{bounds.right/2, bounds.bottom/2};
            ClipCursor(nullptr);
            if (!ClientToScreen(window, &center) || !SetCursorPos(center.x,center.y)) {
                uiState().releaseHotkey(kRadialSlot);
                return false;
            }
            radialEpoch = view->worldEpoch;
            radialWindow = window;
            radialKey = virtualKey;
            return true;
        }
        for(std::size_t index=input::kDirectMenuHotkeyFirst;
            index<input::kDirectMenuHotkeyFirst+input::kDirectMenuHotkeyCount;++index) {
            auto const hotkey=uiState().inputHotkey(index);
            if(!hotkey.key || hotkey.key!=virtualKey || hotkey.modifiers!=modifiers)continue;
            if(uiState().firstHotkeyConflict(index))continue;
            if(now>=uiState().ignoreHotkeyUntil() && uiState().tryPressHotkey(index)) {
                if(!requestMenuRoute(input::menuRouteForHotkey(index),allowDirectRoutes,gameWindow)) {
                    uiState().releaseHotkey(index);
                    return false;
                }
            }
            return true;
        }
    }
    if (isGuiVisible()) return false;

    for (std::size_t index = 0; index < input::kMoveHotkeyCount; ++index) {
        auto const hotkey = uiState().inputHotkey(index + input::kMoveHotkeyFirst);
        if (hotkey.key == virtualKey && hotkey.modifiers == modifiers) {
            if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
                && uiState().tryPressHotkey(index + input::kMoveHotkeyFirst)) {
                queueViewRelativeMove(
                    static_cast<input::HotkeyId>(index + input::kMoveHotkeyFirst)
                );
            }
            return true;
        }
    }

    auto const layerIncreaseHotkey = uiState().inputHotkey(kLayerIncreaseHotkeyIndex);
    if (layerIncreaseHotkey.key != 0 && virtualKey == layerIncreaseHotkey.key
        && modifiers == layerIncreaseHotkey.modifiers) {
        if (!detail::StructureSession::getInstance().layerDisplayEnabled()) return false;
        if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
            && uiState().tryPressHotkey(kLayerIncreaseHotkeyIndex)) {
            uiState().queueLayerDelta(1);
        }
        return true;
    }
    auto const layerDecreaseHotkey = uiState().inputHotkey(kLayerDecreaseHotkeyIndex);
    if (layerDecreaseHotkey.key != 0 && virtualKey == layerDecreaseHotkey.key
        && modifiers == layerDecreaseHotkey.modifiers) {
        if (!detail::StructureSession::getInstance().layerDisplayEnabled()) return false;
        if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
            && uiState().tryPressHotkey(kLayerDecreaseHotkeyIndex)) {
            uiState().queueLayerDelta(-1);
        }
        return true;
    }
    auto const loadProjectionHotkey = uiState().inputHotkey(kLoadProjectionHotkeyIndex);
    if (loadProjectionHotkey.key != 0 && virtualKey == loadProjectionHotkey.key
        && modifiers == loadProjectionHotkey.modifiers) {
        if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
            && uiState().tryPressHotkey(kLoadProjectionHotkeyIndex)) {
            uiState().queueLoadProjection();
        }
        return true;
    }
    auto const closeProjectionHotkey = uiState().inputHotkey(kCloseProjectionHotkeyIndex);
    if (closeProjectionHotkey.key != 0 && virtualKey == closeProjectionHotkey.key
        && modifiers == closeProjectionHotkey.modifiers) {
        if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
            && uiState().tryPressHotkey(kCloseProjectionHotkeyIndex)) {
            uiState().queueCloseProjection();
        }
        return true;
    }
    auto const toggleManualHotkey = uiState().inputHotkey(kToggleManualPlacementHotkeyIndex);
    if (toggleManualHotkey.key != 0 && virtualKey == toggleManualHotkey.key
        && modifiers == toggleManualHotkey.modifiers) {
        if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
            && uiState().tryPressHotkey(kToggleManualPlacementHotkeyIndex)) {
            uiState().queueToggleManualPlacement();
        }
        return true;
    }
    auto const toggleEasyHotkey = uiState().inputHotkey(kToggleEasyPlaceHotkeyIndex);
    if (toggleEasyHotkey.key != 0 && virtualKey == toggleEasyHotkey.key
        && modifiers == toggleEasyHotkey.modifiers) {
        if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
            && uiState().tryPressHotkey(kToggleEasyPlaceHotkeyIndex)) {
            uiState().queueToggleEasyPlace();
        }
        return true;
    }
    auto const toggleRangeHotkey = uiState().inputHotkey(kToggleRangePlaceHotkeyIndex);
    if (toggleRangeHotkey.key != 0 && virtualKey == toggleRangeHotkey.key
        && modifiers == toggleRangeHotkey.modifiers) {
        if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
            && uiState().tryPressHotkey(kToggleRangePlaceHotkeyIndex)) {
            uiState().queueToggleRangePlace();
        }
        return true;
    }
    auto const toggleEasyMultiHotkey = uiState().inputHotkey(kToggleEasyPlaceMultiHotkeyIndex);
    if (toggleEasyMultiHotkey.key != 0 && virtualKey == toggleEasyMultiHotkey.key
        && modifiers == toggleEasyMultiHotkey.modifiers) {
        if (GetTickCount64() >= uiState().ignoreHotkeyUntil()
            && uiState().tryPressHotkey(kToggleEasyPlaceMultiHotkeyIndex)) {
            uiState().queueToggleEasyPlaceMulti();
        }
        return true;
    }
    return false;
}

bool handleGuiHotkeyKeyUp(unsigned int virtualKey) {
    if (virtualKey == VK_CONTROL || virtualKey == VK_LCONTROL || virtualKey == VK_RCONTROL) {
        uiState().setControlHeld(false);
        return false;
    }
    if (virtualKey == VK_MENU || virtualKey == VK_LMENU || virtualKey == VK_RMENU) {
        uiState().setAltHeld(false);
        return false;
    }
    if (virtualKey == VK_SHIFT || virtualKey == VK_LSHIFT || virtualKey == VK_RSHIFT) {
        uiState().setShiftHeld(false);
        return false;
    }

    bool const handled = uiState().releaseHotkeysForKey(virtualKey, GetTickCount64());
    if (!virtualKey || radialKey.load() != virtualKey || !radialKey.exchange(0)) return handled;
    auto const window = radialWindow.load();
    auto const sector = radialSelection(window);
    auto const view = capture::getClientViewSnapshot();
    auto const now = GetTickCount64();
    if (sector < 0 || !view || view->worldEpoch != radialEpoch.load() || !view->gameplayInputEnabled
        || now < view->sampledAtMillis || now-view->sampledAtMillis > 250 || overlay::companion::isVisible()
        || isGuiVisible() || uiState().nativeTextInputBlocked() || uiState().uiInteractionBlocked()) return true;
    using A = input::RadialAction;
    using R = input::MenuRoute;
    auto const action = static_cast<A>(uiState().radialLayout()[sector]);
    auto open = [&](R route) { requestMenuRoute(route, true, reinterpret_cast<std::uintptr_t>(window)); };
    switch (action) {
    case A::Materials: open(R::Materials); break;
    case A::Verification: open(R::Verification); break;
    case A::Files: open(R::Files); break;
    case A::Placed: open(R::Placed); break;
    case A::Next: uiState().queueLayerDelta(1); break;
    case A::Previous: uiState().queueLayerDelta(-1); break;
    case A::Easy: uiState().queueToggleEasyPlace(); break;
    case A::Fast: uiState().queueToggleEasyPlaceMulti(); break;
    case A::Manual: uiState().queueToggleManualPlacement(); break;
    case A::Range: uiState().queueToggleRangePlace(); break;
    case A::Visibility:
    case A::AllLayers: pendingRadial = action; break;
    default: break;
    }
    return true;
}

bool handleProjectionOffsetWheel(short wheelDelta) {
    if (overlay::companion::isVisible() || isGuiVisible()
        || !uiState().projectionOffsetModifiersHeld()
        || !detail::StructureSession::getInstance().hasLoaded()) {
        return false;
    }

    auto const view = capture::getClientViewSnapshot();
    if (!view) return false;

    auto const steps = static_cast<int>(wheelDelta) / WHEEL_DELTA;
    if (steps == 0) return false;
    auto const step = input::viewForwardStep(view->forward[0], view->forward[1], view->forward[2], steps);
    if (!step.valid) return false;
    uiState().queueOffsetDelta(step.dx, step.dy, step.dz);
    return true;
}

void resetHotkeyState() {
    radialKey = 0;
    uiState().resetHotkeyState();
}

namespace {
bool advanceCompletedLayer(detail::StructureSession& session,bool manualChange) {
    static detail::AutoLayer tracker;
    static std::uint64_t nextCheck{};
    if (!place::fast::autoLayer || manualChange || isGuiVisible() || overlay::companion::isVisible()) {
        tracker={};
        return false;
    }
    auto const now=GetTickCount64();
    if (now<nextCheck) return false;
    nextCheck=now+100;
    auto const t=session.transform();
    if (!t.visible || t.layerDisplayMode==LayerDisplayMode::All || t.layerAxis==LayerAxis::Material
        || projection::isDimensionSuspended()) {tracker={};return false;}
    auto const loaded=session.loaded();
    auto const key=projection::getMaterialProgressKey();
    if (!loaded || !key || loaded->generation!=key->structureGeneration
        || key->layerDisplayMode!=t.layerDisplayMode || key->displayLayer!=t.displayLayer
        || key->layerAxis!=t.layerAxis || key->rotation!=t.rotation || key->mirror!=t.mirror
        || key->offsetX!=t.offsetX || key->offsetY!=t.offsetY || key->offsetZ!=t.offsetZ) {
        tracker={};
        return false;
    }
    auto const step=tracker.observe(*key,projection::getBuildProgress(),
        detail::maxLayerFor(*loaded,t.layerAxis,t.rotation),now);
    if (!step || projection::getMaterialProgressKey()!=key || session.loaded()!=loaded
        || session.transform()!=t) return false;
    return session.adjustDisplayLayer(step);
}
}

void processPendingActions() {
    if (projection::consumeWorldExitRequest()) {
        place::resetWorldSession();
        capture::clear();
        resetWorldSession();
        // The mode is a user preference, not world state: restore it only after
        // the previous world's queues and pointers have been dropped.
        place::restoreDesiredPlacementMode();
        showActionHint(
            i18n::Message{i18n::TextKey::ActionHintWorldExited},
            kProjectionLifecycleHintDurationMs
        );
        return;
    }

    schematic::processControl();
    processPreparedStructureLoad();
    // Drain at most one world-edit batch per tick. A large operation therefore
    // spreads across ticks instead of stalling the server in one frame.
    worldedit::tick();

    auto& session = detail::StructureSession::getInstance();
    auto const pending = uiState().consumePendingHotkeyActions();
    auto const layerActionEnabled = pending.layerDelta != 0
        && session.transform().layerDisplayMode != LayerDisplayMode::All;
    bool changed = pending.offsetX != 0 || pending.offsetY != 0 || pending.offsetZ != 0 || layerActionEnabled;
    auto const radial = pendingRadial.exchange(input::RadialAction::None);
    if (session.hasLoaded() && radial == input::RadialAction::Visibility)
        changed = session.setVisible(!session.visible()) || changed;
    if (session.hasLoaded() && radial == input::RadialAction::AllLayers) {
        auto const mode = session.transform().layerDisplayMode;
        if (mode != LayerDisplayMode::All) previousLayerMode = mode;
        changed = session.setLayerDisplayMode(mode == LayerDisplayMode::All
            ? previousLayerMode : LayerDisplayMode::All) || changed;
    }
    session.adjustOffsets(pending.offsetX, pending.offsetY, pending.offsetZ);
    if (layerActionEnabled) session.adjustDisplayLayer(pending.layerDelta);
    if (advanceCompletedLayer(session,changed || pending.loadProjection || pending.closeProjection)) changed=true;

    if (pending.loadProjection) {
        restoreSavedProjection();
        showActionHint(i18n::Message{i18n::TextKey::ActionHintLoadProjection});
    }
    if (pending.closeProjection) {
        clear();
        saveSettings();
        showActionHint(i18n::Message{i18n::TextKey::ActionHintCloseProjection});
    }
    // Toggle hotkeys share one exclusive, persisted path: the runtime mode and
    // the desired mode change together, and the settings save below makes the
    // choice survive a restart. The consent gate that used to guard manual
    // placement was removed with the other normal-mode gates; the authorization
    // and placement-safety checks in the executor are unchanged.
    auto toggleMode = [&](place::PlacementMode target) {
        auto const next = place::togglePlacementMode(target);
        if (!next) return;
        changed = true;
        if (*next == place::PlacementMode::Off) {
            showActionHint(i18n::Message{i18n::TextKey::HintAssistedDisabled});
            return;
        }
        auto const modeKey = *next == place::PlacementMode::Manual
            ? i18n::TextKey::ModeManual
            : *next == place::PlacementMode::Easy
                ? i18n::TextKey::ModeEasy
                : *next == place::PlacementMode::EasyMulti
                    ? i18n::TextKey::ModeEasyMulti
                    : i18n::TextKey::ModeRange;
        i18n::Message message{session.hasLoaded()
            ? i18n::TextKey::HintModeEnabled
            : i18n::TextKey::HintModeEnabledNoStructure};
        message.args[0] = i18n::tr(modeKey);
        showActionHint(message);
    };
    if (pending.toggleEasyPlace) toggleMode(place::PlacementMode::Easy);
    if (pending.toggleEasyPlaceMulti) toggleMode(place::PlacementMode::EasyMulti);
    if (pending.toggleRangePlace) toggleMode(place::PlacementMode::Range);
    if (pending.toggleManualPlacement) toggleMode(place::PlacementMode::Manual);

    changed = pending.settingsSave || changed;
    if (changed) saveSettings();
}

void resetDimensionSession() {
    gRegionSourceCache.reset();
    schematic::retireActiveProjection();
    uiState().cancelMenuRoutes();
    detail::invalidateMaterialList();
}

bool hasHudInfo() {
    if (!hudContextAvailable()) return false;
    if (!detail::StructureSession::getInstance().hasLoaded()) return false;
    // The material HUD renders independently of the projection HUD, so the
    // overlay must draw when it is enabled even if the projection HUD is off.
    if (materialHudEnabled()) return true;
    auto const hud = uiState().hud();
    return hud.hasVisibleFields();
}

namespace {
// Render-thread only. renderHud records its rect + corner each frame so
// renderMaterialHud (drawn right after, same frame) can stack clear of it when
// they share a corner. `frame` guards against stale reads.
struct ProjectionHudLayout {
    int   frame{-1};
    int   position{1};
    float topY{0.0f};
    float bottomY{0.0f};
};
ProjectionHudLayout  gProjectionHudLayout;
} // namespace

bool experimentalConsentGiven() {
    return uiState().experimentalConsentGiven();
}

void setExperimentalConsentGiven(bool given) {
    uiState().setExperimentalConsentGiven(given);
}

bool materialHudEnabled() {
    return uiState().materialHudEnabled();
}

void setMaterialHudEnabled(bool enabled) {
    uiState().setMaterialHudEnabled(enabled);
}

int materialHudPosition() {
    return uiState().materialHudPosition();
}

void setMaterialHudPosition(int position) {
    uiState().setMaterialHudPosition(position);
}

void showActionHint(i18n::Message message, std::uint64_t durationMs) {
    uiState().setActionHint(std::move(message), GetTickCount64() + durationMs);
}

i18n::Message makeLoadedStatusMessage(LoadedStructure const& loaded) {
    char sizeText[64]{};
    std::snprintf(
        sizeText, sizeof(sizeText), "%d x %d x %d", loaded.sizeX, loaded.sizeY, loaded.sizeZ
    );
    char blocksText[96]{};
    std::snprintf(
        blocksText, sizeof(blocksText), "%llu  |  Palette %llu",
        static_cast<unsigned long long>(loaded.renderBlocks.size()),
        static_cast<unsigned long long>(loaded.paletteEntries)
    );
    return {
        i18n::TextKey::StatusLoaded,
        {detail::pathToUtf8(loaded.sourcePath.filename()), sizeText, blocksText}
    };
}

bool actionHintActive() {
    auto const now=GetTickCount64();
    return detail::hudScreenAvailable(capture::getClientViewSnapshot(),now)
        && now < uiState().actionHintExpiry();
}

void renderActionHint() {
    auto const now = GetTickCount64();
    if (!detail::hudScreenAvailable(capture::getClientViewSnapshot(),now)) return;
    auto const hint = uiState().actionHint();
    auto const expiry = hint.expiry;
    if (now >= expiry) return;
    if (hint.text.empty()) return;

    auto const remaining = expiry - now;
    float const alpha = remaining < 300 ? static_cast<float>(remaining) / 300.0f : 1.0f;
    auto const displaySize = ImGui::GetIO().DisplaySize;
    float const uiScale = std::clamp(
        std::min(displaySize.x / 1920.0f, displaySize.y / 1080.0f), 1.0f, 5.0f
    );
    auto const metrics = lholo::ui::calculateMetrics(displaySize, uiScale);
    lholo::ui::applyFluentTheme(metrics);

    // Centered horizontally, sitting just above the hotbar like JE's action bar.
    ImGui::SetNextWindowPos(
        ImVec2(displaySize.x * 0.5f, displaySize.y * kActionHintVerticalScreenRatio),
        ImGuiCond_Always,
        ImVec2(0.5f, 0.5f)
    );
    // Same neutral background as the HUDs: this bar used to carry its own
    // purple accent, which no longer matched either the Fluent theme or the
    // HUD next to it. Only the fade alpha is specific to the hint.
    ImGui::SetNextWindowBgAlpha(kOverlayWindowBgAlpha * alpha);
    auto hintText = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    hintText.w *= alpha;
    ImGui::PushStyleColor(ImGuiCol_Text, hintText);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, metrics.rounding * 0.6f);
    ImGui::PushStyleVar(
        ImGuiStyleVar_WindowPadding, ImVec2(metrics.sectionPadding, metrics.gap)
    );
    constexpr auto flags = ImGuiWindowFlags_NoDecoration
        | ImGuiWindowFlags_AlwaysAutoResize
        | ImGuiWindowFlags_NoSavedSettings
        | ImGuiWindowFlags_NoFocusOnAppearing
        | ImGuiWindowFlags_NoBringToFrontOnFocus
        | ImGuiWindowFlags_NoNavInputs
        | ImGuiWindowFlags_NoNavFocus
        | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##LHoloActionHint", nullptr, flags)) {
        ImGui::TextUnformatted(hint.text.c_str());
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

void renderHud() {
    if (isGuiVisible()) return;
    if (!hudContextAvailable()) return;
    auto const hud = uiState().hud();
    if (!hud.hasVisibleFields()) return;
    auto const showFileName = hud.showFileName;
    auto const showLayer = hud.showLayer;
    auto const showOverallProgress = hud.showOverallProgress;
    auto const showProgress = hud.showProgress;
    auto const showWrongState = hud.showWrongState;
    auto const showWrongType = hud.showWrongType;
    auto const showExtraBlocks = hud.showExtraBlocks;
    auto const showProjectedBlockName = hud.showProjectedBlockName;

    auto const sessionSnapshot = detail::StructureSession::getInstance().snapshot();
    if (!sessionSnapshot.loaded) return;
    auto const fileName = detail::pathToUtf8(sessionSnapshot.loaded->sourcePath.filename());
    auto const layerAxis = sessionSnapshot.transform.layerAxis;
    auto const layerMode = sessionSnapshot.transform.layerDisplayMode;
    auto const maxLayer = layerAxis == LayerAxis::Material
        ? std::max(0, static_cast<int>(sessionSnapshot.loaded->materialCount) - 1)
        : detail::maxLayerFor(*sessionSnapshot.loaded,layerAxis,sessionSnapshot.transform.rotation);

    auto const displaySize = ImGui::GetIO().DisplaySize;
    auto uiScale = hud.uiScale;
    if (uiScale <= 0.0f) {
        uiScale = std::clamp(
            std::min(displaySize.x / 1920.0f, displaySize.y / 1080.0f),
            1.0f,
            5.0f
        );
    }
    auto const customLayout=uiState().hudLayout(0);
    auto hudMetrics = lholo::ui::calculateMetrics(displaySize, uiScale);
    lholo::ui::applyFluentTheme(hudMetrics);
    // Per-window scaling retains the existing theme and shared font atlas.
    float const panelScale=lholo::ui::hudScaleMultiplier(hudMetrics.scale,customLayout);
    hudMetrics.scale*=panelScale;hudMetrics.gap*=panelScale;hudMetrics.outerPadding*=panelScale;
    hudMetrics.sectionPadding*=panelScale;hudMetrics.rounding*=panelScale;
    auto const currentLayer = std::clamp(
        sessionSnapshot.transform.displayLayer,
        0,
        maxLayer
    );

    auto const hudPosition = std::clamp(hud.position, 0, 3);
    auto const right = hudPosition >= 2;
    auto const bottom = (hudPosition & 1) != 0;
    auto const margin = hudMetrics.outerPadding;
    ImGui::SetNextWindowPos(
        customLayout.custom?ImVec2((customLayout.anchor%3)*.5f*displaySize.x+customLayout.x,(customLayout.anchor/3)*.5f*displaySize.y+customLayout.y):ImVec2(right ? displaySize.x - margin : margin, bottom ? displaySize.y - margin : margin),
        ImGuiCond_Always,
        customLayout.custom?ImVec2((customLayout.anchor%3)*.5f,(customLayout.anchor/3)*.5f):ImVec2(right ? 1.0f : 0.0f, bottom ? 1.0f : 0.0f)
    );
    ImGui::SetNextWindowBgAlpha(kOverlayWindowBgAlpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, hudMetrics.rounding * 0.7f);
    ImGui::PushStyleVar(
        ImGuiStyleVar_WindowPadding,
        ImVec2(hudMetrics.sectionPadding, hudMetrics.gap)
    );
    constexpr auto flags = ImGuiWindowFlags_NoDecoration
        | ImGuiWindowFlags_AlwaysAutoResize
        | ImGuiWindowFlags_NoSavedSettings
        | ImGuiWindowFlags_NoFocusOnAppearing
        | ImGuiWindowFlags_NoBringToFrontOnFocus
        | ImGuiWindowFlags_NoNavInputs
        | ImGuiWindowFlags_NoNavFocus
        | ImGuiWindowFlags_NoInputs;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(ImGui::GetStyle().ItemSpacing.x*panelScale,ImGui::GetStyle().ItemSpacing.y*panelScale));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(ImGui::GetStyle().FramePadding.x*panelScale,ImGui::GetStyle().FramePadding.y*panelScale));
    if (ImGui::Begin("##LHoloHud", nullptr, flags)) {
        ImGui::SetWindowFontScale(panelScale);
        if(customLayout.custom) {
            auto p=ImGui::GetWindowPos(),s=ImGui::GetWindowSize();
            ImGui::SetWindowPos({std::clamp(p.x,0.f,std::max(0.f,displaySize.x-s.x)),std::clamp(p.y,0.f,std::max(0.f,displaySize.y-s.y))});
        }
        if (showFileName) ImGui::Text(i18n::tr(i18n::TextKey::HudFileName), fileName.c_str());
        if (showLayer && layerAxis == LayerAxis::Material) {
            if (layerMode == LayerDisplayMode::All) {
                ImGui::TextUnformatted(i18n::tr(i18n::TextKey::HudMaterialFilterAll));
            } else if (layerMode == LayerDisplayMode::Single) {
                ImGui::Text(
                    i18n::tr(i18n::TextKey::HudMaterialFilterSingle),
                    currentLayer + 1,
                    maxLayer + 1
                );
            } else if (layerMode == LayerDisplayMode::UpToCurrent) {
                ImGui::Text(
                    i18n::tr(i18n::TextKey::HudMaterialFilterUpTo), currentLayer + 1
                );
            } else {
                ImGui::Text(
                    i18n::tr(i18n::TextKey::HudMaterialFilterRange),
                    currentLayer + 1,
                    maxLayer + 1
                );
            }
        } else if (showLayer && layerMode == LayerDisplayMode::All) {
            ImGui::TextUnformatted(i18n::tr(i18n::TextKey::HudRangeAll));
        } else if (showLayer && layerMode == LayerDisplayMode::Single) {
            ImGui::Text(
                i18n::tr(i18n::TextKey::HudCurrentLayer),
                currentLayer,
                maxLayer,
                ui::layerAxisDisplayName(toInt(layerAxis))
            );
        } else if (showLayer && layerMode == LayerDisplayMode::UpToCurrent) {
            ImGui::Text(
                i18n::tr(i18n::TextKey::HudRangeFromZero),
                currentLayer,
                ui::layerAxisDisplayName(toInt(layerAxis))
            );
        } else if (showLayer) {
            ImGui::Text(
                i18n::tr(i18n::TextKey::HudRangeBetween),
                currentLayer,
                maxLayer,
                ui::layerAxisDisplayName(toInt(layerAxis))
            );
        }
        if(showLayer) {
            auto const& t=sessionSnapshot.transform;
            ImGui::Text(i18n::tr(i18n::TextKey::HudTransform),t.offsetX,t.offsetY,t.offsetZ,(t.rotation&3)*90,
                t.mirror==1?"X":t.mirror==2?"Z":"-");
        }
        auto const showAnyProgress = showOverallProgress || showProgress || showWrongState
            || showWrongType || showExtraBlocks;
        projection::BuildProgress progress{};
        // The verifier page is an explicit scan snapshot whereas the existing
        // HUD counters are updated by the render correction worker. Do not
        // mix their differing scopes/timestamps when a completed report exists.
        auto const verification = showAnyProgress
            ? schematic::completedVerifierTallyForHud()
            : std::optional<VerificationTally>{};
        if (showAnyProgress) progress = verification
            ? lholo::ui::verifierTallyBuildProgress(*verification)
            : projection::getBuildProgress();
        if (verification) {
            ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HudVerifierSnapshot));
            ImGui::Text(i18n::tr(i18n::TextKey::VerifierTotals),
                static_cast<unsigned long long>(verification->missing
                    + verification->wrongType + verification->wrongState + verification->extra),
                static_cast<unsigned long long>(verification->correct),
                static_cast<unsigned long long>(verification->unknown + verification->unknownAir));
        }
        if (showOverallProgress) {
            ImGui::Text(
                i18n::tr(i18n::TextKey::HudOverallProgress),
                static_cast<unsigned long long>(progress.placed),
                static_cast<unsigned long long>(progress.total)
            );
        }
        if (showProgress) {
            ImGui::Text(
                i18n::tr(i18n::TextKey::HudBuildProgress),
                static_cast<unsigned long long>(progress.visiblePlaced),
                static_cast<unsigned long long>(progress.visibleTotal)
            );
            auto const summary=lholo::ui::hudProgress(progress.visiblePlaced,progress.visibleTotal);
            if(summary.ratio) {
                char label[32]{};std::snprintf(label,sizeof(label),"%.1f%%",*summary.ratio*100.f);
                ImGui::ProgressBar(*summary.ratio,ImVec2(240*hudMetrics.scale,0),label);
                ImGui::Text(i18n::tr(i18n::TextKey::HudRemaining),static_cast<unsigned long long>(summary.remaining));
            } else ImGui::TextDisabled("%s",i18n::tr(i18n::TextKey::HudProgressUnknown));
        }
        if (showWrongState && progress.wrongState != 0) {
            ImGui::TextColored(
                ImVec4(1.0f, 0.62f, 0.18f, 1.0f),
                i18n::tr(i18n::TextKey::HudWrongState),
                static_cast<unsigned long long>(progress.wrongState)
            );
        }
        if (showWrongType && progress.wrongType != 0) {
            ImGui::TextColored(
                ImVec4(1.0f, 0.28f, 0.24f, 1.0f),
                i18n::tr(i18n::TextKey::HudWrongType),
                static_cast<unsigned long long>(progress.wrongType)
            );
        }
        if (showExtraBlocks && progress.extra != 0) {
            ImGui::TextColored(
                ImVec4(1.0f, 0.30f, 0.90f, 1.0f),
                i18n::tr(i18n::TextKey::HudExtraBlocks),
                static_cast<unsigned long long>(progress.extra)
            );
        }
        auto const aimedProjectedBlock = place::getAimedProjectedBlockName();
        if (showProjectedBlockName && !aimedProjectedBlock.empty()) {
            ImGui::Text(
                i18n::tr(i18n::TextKey::HudProjectedBlock), aimedProjectedBlock.c_str()
            );
        }
        // Show which assisted-placement mode (if any) is currently on.
        char const* const placeMode = place::isManualMode()
            ? i18n::tr(i18n::TextKey::ModeManual)
            : place::isEasyMultiMode()
                ? i18n::tr(i18n::TextKey::ModeEasyMulti)
                : place::isEnabled()
                    ? i18n::tr(i18n::TextKey::ModeEasy)
                    : place::isRangeEnabled() ? i18n::tr(i18n::TextKey::ModeRange) : nullptr;
        if (placeMode) {
            ImGui::TextColored(
                ImVec4(0.45f, 0.85f, 1.0f, 1.0f),
                i18n::tr(i18n::TextKey::HudPlacementMode),
                placeMode
            );
        }
        // Record our rect + corner so the material HUD (drawn right after) can
        // account for an optional placement hint.
        bool const easy = place::placementMode() == place::PlacementMode::Easy;
        if (easy || (place::isEasyMultiMode() && !place::fast::legacy())) {
            auto const now = GetTickCount64();
            if (auto reason = easy ? place::fast::easyFailureAt(now) : place::fast::failureAt(now)) {
                using S=place::fast::Stop;
                using K=i18n::TextKey;
                auto const key=[&] {
                    switch (*reason) {
                    case S::Locked: return K::StopLocked;
                    case S::Material: return K::StopMaterial;
                    case S::Support: return K::StopSupport;
                    case S::Family: return K::StopFamily;
                    case S::Prediction: return K::StopPrediction;
                    case S::Equipment: return K::StopEquipment;
                    case S::Inventory: return K::StopInventory;
                    case S::Correction: return K::StopCorrection;
                    default: return K::StopUncertain;
                    }
                }();
                ImGui::TextColored(ImVec4(1.f,.72f,.26f,1.f),"%s",i18n::tr(key));
            }
        }
        gProjectionHudLayout.frame = ImGui::GetFrameCount();
        gProjectionHudLayout.position = customLayout.custom?-1:hudPosition;
        gProjectionHudLayout.topY = ImGui::GetWindowPos().y;
        gProjectionHudLayout.bottomY = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
}

void renderMaterialHud() {
    if (isGuiVisible()) return;
    if (!hudContextAvailable()) return;
    if (!materialHudEnabled()) return;
    auto const hud = uiState().hud();
    if (!detail::StructureSession::getInstance().hasLoaded()) return;
    // Both vectors come from one immutable owner so they stay index-aligned. The
    // tracker publishes only the current visible layer's missing materials;
    // this present thread performs no structure or inventory scans.
    auto const owner = uiState().materialHudView();
    detail::MaterialHudSnapshot const empty;
    auto const& snapshot = owner ? *owner : empty;
    auto const& materials = snapshot.requirements;
    auto const& available = snapshot.available;

    struct Row {
        std::size_t index;
        std::uint64_t missing;
        bool known;
    };
    // Reuse sorted HUD rows while the immutable snapshot owner is unchanged.
    // Keep that owner alive so row indices never reference retired storage.
    static std::shared_ptr<detail::MaterialHudSnapshot const> cachedOwner;
    static std::vector<Row> cachedMissing;
    if (cachedOwner != owner) {
        cachedOwner = owner;
        cachedMissing.clear();
        for (std::size_t index = 0; index < materials.size(); ++index) {
            auto const need = materials[index].remaining();
            auto const have = !materials[index].sourceCells && index < available.size() ? std::max(0,available[index]) : 0;
            auto const miss = static_cast<std::uint64_t>(have) >= need
                ? 0ULL : need - static_cast<std::uint64_t>(have);
            bool known=index>=snapshot.availabilityKnown.size() || snapshot.availabilityKnown[index];
            if(!known && need)cachedMissing.push_back({index,need,false});
            else if (miss > 0) cachedMissing.push_back({index, miss,true});
        }
        std::sort(cachedMissing.begin(), cachedMissing.end(),
            [](Row const& a, Row const& b) { return a.missing > b.missing; });
    }
    auto const& missing = cachedMissing;

    auto const displaySize = ImGui::GetIO().DisplaySize;
    float uiScale = hud.uiScale;
    if (uiScale <= 0.0f) {
        uiScale = std::clamp(std::min(displaySize.x / 1920.0f, displaySize.y / 1080.0f), 1.0f, 5.0f);
    }
    auto const customLayout=uiState().hudLayout(1);
    auto metrics = lholo::ui::calculateMetrics(displaySize, uiScale);
    lholo::ui::applyFluentTheme(metrics);
    // Per-window scaling retains the existing theme and shared font atlas.
    float const panelScale=lholo::ui::hudScaleMultiplier(metrics.scale,customLayout);
    metrics.scale*=panelScale;metrics.gap*=panelScale;metrics.outerPadding*=panelScale;
    metrics.sectionPadding*=panelScale;metrics.rounding*=panelScale;
    auto const margin = metrics.outerPadding;
    auto const position = std::clamp(materialHudPosition(), 0, 3);
    bool const right = position >= 2;
    bool const bottom = (position & 1) != 0;
    float anchorX = right ? displaySize.x - margin : margin;
    float anchorY = bottom ? displaySize.y - margin : margin;
    // When the projection HUD occupies the same corner this frame, stack clear
    // of it — above it for a bottom corner, below it for a top corner.
    if (gProjectionHudLayout.frame == ImGui::GetFrameCount()
        && gProjectionHudLayout.position == position) {
        if (bottom) {
            anchorY = std::min(anchorY, gProjectionHudLayout.topY - metrics.gap);
        } else {
            anchorY = std::max(anchorY, gProjectionHudLayout.bottomY + metrics.gap);
        }
    }
    ImGui::SetNextWindowPos(
        customLayout.custom?ImVec2((customLayout.anchor%3)*.5f*displaySize.x+customLayout.x,(customLayout.anchor/3)*.5f*displaySize.y+customLayout.y):ImVec2(anchorX, anchorY), ImGuiCond_Always, customLayout.custom?ImVec2((customLayout.anchor%3)*.5f,(customLayout.anchor/3)*.5f):ImVec2(right ? 1.0f : 0.0f, bottom ? 1.0f : 0.0f)
    );
    ImGui::SetNextWindowBgAlpha(kOverlayWindowBgAlpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, metrics.rounding * 0.7f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(metrics.sectionPadding, metrics.gap));
    constexpr auto flags = ImGuiWindowFlags_NoDecoration
        | ImGuiWindowFlags_AlwaysAutoResize
        | ImGuiWindowFlags_NoSavedSettings
        | ImGuiWindowFlags_NoFocusOnAppearing
        | ImGuiWindowFlags_NoBringToFrontOnFocus
        | ImGuiWindowFlags_NoNavInputs
        | ImGuiWindowFlags_NoNavFocus
        | ImGuiWindowFlags_NoInputs;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(ImGui::GetStyle().ItemSpacing.x*panelScale,ImGui::GetStyle().ItemSpacing.y*panelScale));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(ImGui::GetStyle().FramePadding.x*panelScale,ImGui::GetStyle().FramePadding.y*panelScale));
    if (ImGui::Begin("##LHoloMaterialHud", nullptr, flags)) {
        ImGui::SetWindowFontScale(panelScale);
        if(customLayout.custom) {
            auto p=ImGui::GetWindowPos(),s=ImGui::GetWindowSize();
            ImGui::SetWindowPos({std::clamp(p.x,0.f,std::max(0.f,displaySize.x-s.x)),std::clamp(p.y,0.f,std::max(0.f,displaySize.y-s.y))});
        }
        ImGui::TextUnformatted(i18n::tr(i18n::TextKey::MaterialHudTitle));
        ImGui::Separator();
        std::uint64_t unconfirmed{};for(auto const& row:materials)unconfirmed+=row.unknown;
        if(unconfirmed)ImGui::TextDisabled("%s: %llu",i18n::tr(i18n::TextKey::MaterialsLedgerUnknown),static_cast<unsigned long long>(unconfirmed));
        if (!snapshot.ready) {
            ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::MaterialHudScanning));
        } else if (!snapshot.availabilityComplete) {
            ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::SchematicInventoryUnavailable));
        } else if (missing.empty()) {
            ImGui::TextColored(
                ImVec4(0.55f, 0.85f, 0.40f, 1.0f),
                "%s",
                i18n::tr(i18n::TextKey::MaterialHudComplete)
            );
        } else {
            lholo::ui::MissingTotal total;bool uncertain=false;
            for(auto const& row:missing){if(row.known)total.add(row.missing);else uncertain=true;}
            if(uncertain)ImGui::TextDisabled("%s",i18n::tr(i18n::TextKey::SchematicInventoryUnavailable));
            if(total.exact && !uncertain)ImGui::Text(i18n::tr(i18n::TextKey::MaterialHudSummary),missing.size(),static_cast<unsigned long long>(total.value));
            else ImGui::Text(i18n::tr(i18n::TextKey::MaterialHudTypes),missing.size());
            constexpr std::size_t kMaxRows = 14;
            for (std::size_t index = 0; index < missing.size() && index < kMaxRows; ++index) {
                auto const& row = missing[index];
                // JE Litematica style: name then the missing amount broken into
                // stacks, e.g. "白色玻璃  111 (1 x 64 + 47)".
                ImGui::TextColored(
                    ImVec4(1.0f, 0.62f, 0.20f, 1.0f), "%s  %s",
                    lholo::ui::materialDisplayName(materials[row.index].displayName, materials[row.index].nameKey),
                    (lholo::ui::formatStackCount(row.missing, materials[row.index].stackSize)+(row.known?"":" ?")).c_str()
                );
            }
            if (missing.size() > kMaxRows) {
                ImGui::TextDisabled(
                    i18n::tr(i18n::TextKey::MaterialHudMore), missing.size() - kMaxRows
                );
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
}

void renderGui() {
    if (radialKey.load()) {
        ui::drawRadial(uiState().radialLayout(), radialSelection(radialWindow.load()));
        return;
    }
    if (uiState().guiVisible()) lholo::ui::renderStructureMenu();
}

void loadSettings() {
    auto const path = settingsPath();
    try {
        // A bundled default config is only installed on the very first run.
        // Existing user settings take precedence on all subsequent updates.
        auto const templatePath = LHolo::getInstance().getSelf().getModDir() / "config.default.json";
        (void)lholo::settings::installDefaultSettingsIfMissing(path, templatePath);
        auto& session = detail::StructureSession::getInstance();
        lholo::settings::Settings settings;
        if (!lholo::settings::loadSettingsFile(path, settings)) {
            detail::setClientOnlyGrabEnabled(detail::hasLegacyClientOnlyGrabMarker());
            saveSettings();
            return;
        }
        // One-time migration: explicit JSON preference always takes
        // precedence over the obsolete marker (including explicit OFF).
        bool const needsMigration=!settings.clientOnlyGrabConfigured;
        detail::setClientOnlyGrabModifiers(settings.clientOnlyGrabModifiers);
        detail::setClientOnlyGrabEnabled(
            needsMigration ? detail::hasLegacyClientOnlyGrabMarker()
                           : settings.clientOnlyGrabEnabled);
        if (!i18n::setLanguageByCode(settings.language)) {
            logger().warn(
                "Invalid interface language '{}'; using '{}'",
                settings.language,
                i18n::kDefaultLanguageCode
            );
        }
        session.setLastPath(settings.lastStructurePath);
        uiState().setUiScale(std::clamp(settings.uiScale, 0.0f, 5.0f));
        projection::setOpacity(settings.opacity);
        projection::setCorrectionFillOpacity(settings.correctionFillOpacity);
        projection::setCorrectionOutlineOpacity(settings.correctionOutlineOpacity);
        projection::setComparisonStrength(settings.comparisonStrength);
        projection::setCorrectionOutlineWidth(settings.correctionOutlineWidth);
        projection::setStructureBoundsEnabled(settings.structureBoundsEnabled);
        projection::setRegionBoundsEnabled(settings.regionBoundsEnabled);
        projection::setCorrectionSeeThrough(settings.correctionSeeThrough);
        projection::setMissingSeeThrough(settings.missingSeeThrough);
        setExperimentalConsentGiven(settings.experimentalConsent);
        setMaterialHudEnabled(settings.materialHudEnabled);
        setMaterialHudPosition(settings.materialHudPosition);
        // Transform and layer state are session-local. Only the explicit
        // "restore last projection" record below is persisted.
        session.resetTransform();
        auto hud = uiState().hud();
        hud.enabled = settings.hudEnabled;
        hud.showFileName = settings.hudShowFileName;
        hud.showLayer = settings.hudShowLayer;
        hud.showOverallProgress = settings.hudShowOverallProgress;
        hud.showProgress = settings.hudShowProgress;
        hud.showWrongState = settings.hudShowWrongState;
        hud.showWrongType = settings.hudShowWrongType;
        hud.showExtraBlocks = settings.hudShowExtraBlocks;
        hud.showProjectedBlockName = settings.hudShowProjectedBlockName;
        hud.position = std::clamp(settings.hudPosition, 0, 3);
        uiState().applyHud(hud);
        // The selected assisted-placement route is a user preference: restore
        // it on startup and let the world-transition path re-apply it after the
        // previous world's transient queues have been dropped. Legacy files
        // without the field safely default to Off.
        place::setPlacementMode(static_cast<place::PlacementMode>(
            place::isValidPlacementMode(settings.placementMode)
                ? settings.placementMode : 0));
        place::setManualPlacementAllowedItems(settings.manualPlacementAllowedItems);
        place::setPlacementRadius(std::clamp(settings.placementRadius, 1, 4));
        place::setEasyPlaceColumnDepth(std::clamp(settings.easyPlaceColumnDepth, 1, 4));
        place::fast::restriction=std::clamp(settings.fastRestriction,0,3);
        place::fast::retain=settings.fastRetain;
        place::fast::protectedSlots=settings.protectedSlots;
        place::fast::restoreHand=settings.restoreHand;
        place::fast::failureHud=settings.failureHud;
        place::fast::autoLayer=settings.autoLayer;
        place::setEasyPlaceMaxPerTick(std::clamp(settings.easyPlaceMaxPerTick, 1, 4));
        place::setAutoPlacementBreakCooldownSeconds(
            std::clamp(settings.autoPlacementBreakCooldownSeconds, 0, 60)
        );
        uiState().setHotkey(
            kGuiHotkeyIndex,
            std::clamp(settings.guiHotkey, 0, 255),
            std::clamp(settings.guiHotkeyModifiers, 0, 7)
        );
        uiState().setProjectionOffsetWheelEnabled(settings.projectionOffsetWheelEnabled);
        uiState().setProjectionOffsetModifiers(
            static_cast<unsigned int>(std::clamp(settings.projectionOffsetModifiers, 0, 7)));
        for(unsigned i=0;i<2;++i)uiState().setHudLayout(i,settings.hudLayouts[i]);
        uiState().setHotkey(
            kLayerIncreaseHotkeyIndex,
            std::clamp(settings.layerIncreaseHotkey, 0, 255),
            std::clamp(settings.layerIncreaseHotkeyModifiers, 0, 7)
        );
        uiState().setHotkey(
            kLayerDecreaseHotkeyIndex,
            std::clamp(settings.layerDecreaseHotkey, 0, 255),
            std::clamp(settings.layerDecreaseHotkeyModifiers, 0, 7)
        );
        for (std::size_t index = 0; index < input::kMoveHotkeyCount; ++index) {
            uiState().setHotkey(
                index + input::kMoveHotkeyFirst,
                std::clamp(settings.moveHotkeys[index], 0, 255),
                std::clamp(settings.moveHotkeyModifiers[index], 0, 7)
            );
        }
        uiState().setHotkey(
            kLoadProjectionHotkeyIndex,
            std::clamp(settings.loadProjectionHotkey, 0, 255),
            std::clamp(settings.loadProjectionHotkeyModifiers, 0, 7)
        );
        uiState().setHotkey(
            kCloseProjectionHotkeyIndex,
            std::clamp(settings.closeProjectionHotkey, 0, 255),
            std::clamp(settings.closeProjectionHotkeyModifiers, 0, 7)
        );
        uiState().setHotkey(
            kToggleManualPlacementHotkeyIndex,
            std::clamp(settings.toggleManualHotkey, 0, 255),
            std::clamp(settings.toggleManualHotkeyModifiers, 0, 7)
        );
        uiState().setHotkey(
            kToggleEasyPlaceHotkeyIndex,
            std::clamp(settings.toggleEasyPlaceHotkey, 0, 255),
            std::clamp(settings.toggleEasyPlaceHotkeyModifiers, 0, 7)
        );
        uiState().setHotkey(
            kToggleRangePlaceHotkeyIndex,
            std::clamp(settings.toggleRangePlaceHotkey, 0, 255),
            std::clamp(settings.toggleRangePlaceHotkeyModifiers, 0, 7)
        );
        uiState().setHotkey(
            kRadialSlot, std::clamp(settings.radialHotkey, 0, 255),
            std::clamp(settings.radialHotkeyModifiers, 0, 7));
        uiState().setRadialLayout(settings.radialActions);
        uiState().setHotkey(
            kToggleEasyPlaceMultiHotkeyIndex,
            std::clamp(settings.toggleEasyPlaceMultiHotkey, 0, 255),
            std::clamp(settings.toggleEasyPlaceMultiHotkeyModifiers, 0, 7)
        );
        for(std::size_t index=0;index<input::kDirectMenuHotkeyCount;++index)
            uiState().setHotkey(input::kDirectMenuHotkeyFirst+index,
                std::clamp(settings.directMenuHotkeys[index],0,255),
                std::clamp(settings.directMenuHotkeyModifiers[index],0,7));
        session.setSavedProjection({
            settings.hasSavedProjection,
            settings.savedAnchorX,
            settings.savedAnchorY,
            settings.savedAnchorZ,
            {
                settings.savedRotation,
                std::clamp(settings.savedMirror, 0, 2),
                settings.savedOffsetX,
                settings.savedOffsetY,
                settings.savedOffsetZ,
                layerDisplayModeFromInt(settings.savedLayerDisplayMode),
                settings.savedDisplayLayer,
                layerAxisFromInt(settings.savedLayerAxis),
                settings.savedVisible, settings.savedCountExtras
            },
            settings.savedStructurePath
        });
        if (needsMigration) saveSettings();
        logger().info("Loaded projection settings from {}", path.string());
    } catch (std::exception const& exception) {
        logger().error("Could not load projection settings {}: {}", path.string(), exception.what());
    }
}

void saveSettings() {
    schematic::rememberSelectedTransform();
    auto const path = settingsPath();
    try {
        auto& session = detail::StructureSession::getInstance();
        // Only an active projection may update its restore snapshot. At
        // startup the session-local transform/layer values intentionally
        // reset to defaults; copying those values before the user restores
        // a structure would silently destroy the saved state.
        session.refreshSavedTransformIfActive();
        auto const sessionSnapshot = session.snapshot();
        auto const hud = uiState().hud();
        lholo::settings::Settings settings;
        settings.lastStructurePath = sessionSnapshot.lastPath;
        settings.language = std::string{i18n::languageCode(i18n::language())};
        settings.uiScale = hud.uiScale;
        settings.opacity = projection::getOpacity();
        settings.correctionFillOpacity = projection::getCorrectionFillOpacity();
        settings.correctionOutlineOpacity = projection::getCorrectionOutlineOpacity();
        settings.comparisonStrength = projection::getComparisonStrength();
        settings.correctionOutlineWidth = projection::getCorrectionOutlineWidth();
        settings.structureBoundsEnabled = projection::getStructureBoundsEnabled();
        settings.regionBoundsEnabled = projection::getRegionBoundsEnabled();
        settings.correctionSeeThrough = projection::getCorrectionSeeThrough();
        settings.missingSeeThrough = projection::getMissingSeeThrough();
        settings.experimentalConsent = experimentalConsentGiven();
        settings.clientOnlyGrabEnabled = detail::clientOnlyGrabEnabled();
        settings.clientOnlyGrabModifiers = detail::clientOnlyGrabModifiers();
        settings.materialHudEnabled = materialHudEnabled();
        settings.materialHudPosition = materialHudPosition();
        settings.manualPlacementAllowedItems = place::getManualPlacementAllowedItems();
        settings.placementRadius = place::getPlacementRadius();
        settings.easyPlaceColumnDepth = place::getEasyPlaceColumnDepth();
        settings.fastRestriction = place::fast::restriction.load();
        settings.fastRetain = place::fast::retain.load();
        settings.protectedSlots=place::fast::protectedSlots.load();
        settings.restoreHand=place::fast::restoreHand.load();
        settings.failureHud=place::fast::failureHud.load();
        settings.autoLayer=place::fast::autoLayer.load();
        settings.easyPlaceMaxPerTick = place::getEasyPlaceMaxPerTick();
        settings.autoPlacementBreakCooldownSeconds
            = place::getAutoPlacementBreakCooldownSeconds();
        settings.hudEnabled = hud.enabled;
        settings.hudShowFileName = hud.showFileName;
        settings.hudShowLayer = hud.showLayer;
        settings.hudShowOverallProgress = hud.showOverallProgress;
        settings.hudShowProgress = hud.showProgress;
        settings.hudShowWrongState = hud.showWrongState;
        settings.hudShowWrongType = hud.showWrongType;
        settings.hudShowExtraBlocks = hud.showExtraBlocks;
        settings.hudShowProjectedBlockName = hud.showProjectedBlockName;
        settings.hudPosition = hud.position;
        for(unsigned i=0;i<2;++i)settings.hudLayouts[i]=uiState().hudLayout(i);
        auto const guiHotkey = uiState().hotkey(kGuiHotkeyIndex);
        auto const layerIncreaseHotkey = uiState().hotkey(kLayerIncreaseHotkeyIndex);
        auto const layerDecreaseHotkey = uiState().hotkey(kLayerDecreaseHotkeyIndex);
        settings.guiHotkey = guiHotkey.key;
        settings.guiHotkeyModifiers = guiHotkey.modifiers;
        settings.layerIncreaseHotkey = layerIncreaseHotkey.key;
        settings.layerDecreaseHotkey = layerDecreaseHotkey.key;
        settings.layerIncreaseHotkeyModifiers = layerIncreaseHotkey.modifiers;
        settings.layerDecreaseHotkeyModifiers = layerDecreaseHotkey.modifiers;
        for (std::size_t index = 0; index < settings.moveHotkeys.size(); ++index) {
            auto const moveHotkey = uiState().hotkey(index + input::kMoveHotkeyFirst);
            settings.moveHotkeys[index] = moveHotkey.key;
            settings.moveHotkeyModifiers[index] = moveHotkey.modifiers;
        }
        auto const loadProjectionHotkey = uiState().hotkey(kLoadProjectionHotkeyIndex);
        auto const closeProjectionHotkey = uiState().hotkey(kCloseProjectionHotkeyIndex);
        auto const toggleManualHotkey = uiState().hotkey(kToggleManualPlacementHotkeyIndex);
        settings.loadProjectionHotkey = loadProjectionHotkey.key;
        settings.loadProjectionHotkeyModifiers = loadProjectionHotkey.modifiers;
        settings.closeProjectionHotkey = closeProjectionHotkey.key;
        settings.closeProjectionHotkeyModifiers = closeProjectionHotkey.modifiers;
        settings.toggleManualHotkey = toggleManualHotkey.key;
        settings.toggleManualHotkeyModifiers = toggleManualHotkey.modifiers;
        auto const toggleEasyHotkey = uiState().hotkey(kToggleEasyPlaceHotkeyIndex);
        auto const toggleRangeHotkey = uiState().hotkey(kToggleRangePlaceHotkeyIndex);
        auto const toggleEasyMultiHotkey = uiState().hotkey(kToggleEasyPlaceMultiHotkeyIndex);
        settings.toggleEasyPlaceHotkey = toggleEasyHotkey.key;
        settings.toggleEasyPlaceHotkeyModifiers = toggleEasyHotkey.modifiers;
        settings.toggleRangePlaceHotkey = toggleRangeHotkey.key;
        settings.toggleRangePlaceHotkeyModifiers = toggleRangeHotkey.modifiers;
        auto const radial = uiState().hotkey(kRadialSlot);
        settings.radialHotkey = radial.key;
        settings.radialHotkeyModifiers = radial.modifiers;
        settings.radialActions = uiState().radialLayout();
        settings.toggleEasyPlaceMultiHotkey = toggleEasyMultiHotkey.key;
        settings.toggleEasyPlaceMultiHotkeyModifiers = toggleEasyMultiHotkey.modifiers;
        settings.placementMode = static_cast<int>(place::desiredPlacementMode());
        for(std::size_t index=0;index<input::kDirectMenuHotkeyCount;++index) {
            auto const hotkey=uiState().hotkey(input::kDirectMenuHotkeyFirst+index);
            settings.directMenuHotkeys[index]=hotkey.key;
            settings.directMenuHotkeyModifiers[index]=hotkey.modifiers;
        }
        settings.projectionOffsetWheelEnabled = uiState().projectionOffsetWheelEnabled();
        settings.projectionOffsetModifiers
            = static_cast<int>(uiState().projectionOffsetModifiers());
        settings.hasSavedProjection = sessionSnapshot.saved.available;
        settings.savedAnchorX = sessionSnapshot.saved.anchorX;
        settings.savedAnchorY = sessionSnapshot.saved.anchorY;
        settings.savedAnchorZ = sessionSnapshot.saved.anchorZ;
        settings.savedRotation = sessionSnapshot.saved.transform.rotation;
        settings.savedMirror = sessionSnapshot.saved.transform.mirror;
        settings.savedVisible = sessionSnapshot.saved.transform.visible;
        settings.savedCountExtras = sessionSnapshot.saved.transform.countExtras;
        settings.savedOffsetX = sessionSnapshot.saved.transform.offsetX;
        settings.savedOffsetY = sessionSnapshot.saved.transform.offsetY;
        settings.savedOffsetZ = sessionSnapshot.saved.transform.offsetZ;
        settings.savedLayerDisplayMode = toInt(sessionSnapshot.saved.transform.layerDisplayMode);
        settings.savedDisplayLayer = sessionSnapshot.saved.transform.displayLayer;
        settings.savedLayerAxis = toInt(sessionSnapshot.saved.transform.layerAxis);
        settings.savedStructurePath = sessionSnapshot.saved.structurePath;
        lholo::settings::saveSettingsFile(path, settings);
    } catch (std::exception const& exception) {
        logger().error("Could not save projection settings {}: {}", path.string(), exception.what());
    }
}

std::shared_ptr<LoadedStructure const> getLoaded() {
    return detail::StructureSession::getInstance().loaded();
}

int getRotationQuarterTurns() {
    return detail::StructureSession::getInstance().transform().rotation;
}

int getMirrorMode() {
    return std::clamp(detail::StructureSession::getInstance().transform().mirror, 0, 2);
}

int getOffsetX() { return detail::StructureSession::getInstance().transform().offsetX; }
int getOffsetY() { return detail::StructureSession::getInstance().transform().offsetY; }
int getOffsetZ() { return detail::StructureSession::getInstance().transform().offsetZ; }
LayerDisplayMode getLayerDisplayMode() {
    return detail::StructureSession::getInstance().transform().layerDisplayMode;
}
int getDisplayLayer() { return detail::StructureSession::getInstance().transform().displayLayer; }
LayerAxis getLayerAxis() { return detail::StructureSession::getInstance().transform().layerAxis; }

void recordProjectionAnchor(int x, int y, int z) {
    detail::StructureSession::getInstance().recordProjectionAnchor(x, y, z);
    saveSettings();
}
bool recordProjectionAnchor(std::shared_ptr<LoadedStructure const> const& expected,std::uint64_t generation,int x,int y,int z) {
    if(!detail::StructureSession::getInstance().recordProjectionAnchor(expected,generation,x,y,z))return false;
    saveSettings();return true;
}

// Hotbar lock for the projection-offset wheel gesture: engages only while the
// gesture is enabled, a projection is loaded AND the configured modifier mask
// is held. Deliberately reads the same event-tracked modifier state the wheel
// handler uses, so the lock and the projection move engage under exactly the
// same condition and cost nothing while idle. The mouse-input hook
// (input/MenuInputGuard) consults this to suppress wheel-driven hotbar changes
// at the Bedrock input boundary, so disabling or rebinding the gesture releases
// the wheel immediately instead of waiting for a key-up.
bool scrollLockActive() {
    return getLoaded() != nullptr && uiState().projectionOffsetModifiersHeld();
}

void requestStructureFileLoad(std::string pathText, bool useSourceWorldOrigin) {
    auto& session = detail::StructureSession::getInstance();
    if (pathText.empty()) {
        session.setStatus(i18n::Message{i18n::TextKey::StatusPathEmpty});
        return;
    }

    auto const path = detail::pathFromUtf8(pathText);
    auto const request = schematic::beginProjectionRequest();
    bool handedOff{};
    app::ScopeExit retireFailed([&]() noexcept {if(!handedOff)schematic::failProjectionRequest(request);});
    auto const ticket = gLoadIntent.begin();
    auto const clickView=capture::getClientViewSnapshot();
    auto const requestedAnchor=clickView?clickView->projectionAnchor:std::nullopt;
    gQueuedStructureLoad.reset();
    if (detail::supportsAsyncStructurePreparation(path)) {
        handedOff=startPreparedStructureLoad(
            useSourceWorldOrigin ? PendingStructureLoadMode::NormalAtSourceOrigin
                                 : PendingStructureLoadMode::Normal,
            std::move(pathText),
            ticket,
            {},
            request
        );
        return;
    }

    std::string error;
    auto loaded = detail::loadStructureFile(path, error);
    if (!loaded) {
        gLoadIntent.applyIfCurrent(ticket, [&] {
            session.setStatus(i18n::Message{i18n::TextKey::StatusLoadFailed, {error}});
        });
        logger().error("Could not load structure {}: {}", pathText, error);
        return;
    }
    gLoadIntent.applyIfCurrent(ticket, [&] {
        handedOff=commitNormalStructureLoad(
            std::move(loaded),pathText,request,requestedAnchor,useSourceWorldOrigin);
    });
}

void restoreSavedProjection(std::uint64_t placementId) {
    auto& session = detail::StructureSession::getInstance();
    auto const saved = session.savedProjection();
    auto const& savedPath = saved.structurePath;

    auto const path = detail::pathFromUtf8(savedPath);
    auto const request = schematic::beginProjectionRequest(placementId);
    bool handedOff{};
    app::ScopeExit retireFailed([&]() noexcept {if(!handedOff)schematic::failProjectionRequest(request);});
    auto const ticket = gLoadIntent.begin();
    gQueuedStructureLoad.reset();
    if(auto const view=capture::getClientViewSnapshot()) {
        auto const snap=schematic::snapshot();
        if(snap.worldAvailable){
            if(auto source=lookupCachedSource(path,view->worldEpoch,snap.dimension)){
                auto loaded=detail::makeCachedRegionView(std::move(source));
                gLoadIntent.applyIfCurrent(ticket,[&]{
                    commitRestoredStructureLoad(std::move(loaded),saved,request);
                    handedOff=true;
                });
                return;
            }
        }
    }
    if (detail::supportsAsyncStructurePreparation(path)) {
        handedOff=startPreparedStructureLoad(
            PendingStructureLoadMode::Restore,
            savedPath,
            ticket,
            saved,
            request
        );
        return;
    }

    std::string error;
    auto loaded = detail::loadStructureFile(path, error);
    if (!loaded) {
        gLoadIntent.applyIfCurrent(ticket, [&] {
            session.setStatus(i18n::Message{i18n::TextKey::StatusRestoreFailed, {error}});
        });
        logger().error("Could not restore structure {}: {}", savedPath, error);
        return;
    }
    gLoadIntent.applyIfCurrent(ticket, [&] { commitRestoredStructureLoad(std::move(loaded), saved, request);handedOff=true; });
}

namespace {

void clearProjectionSession(i18n::Message status) {
    // Withdraw the requested structure before waiting for the mesh worker.
    // Otherwise the render hook can observe the old loaded structure in the gap after
    // projection::disable() and immediately enable the projection again.
    // The edit overlay is bound to the loaded generation, so it must be dropped
    // in the same step: a stale overlay must never reach the next structure.
    edit::reset();
    gLoadIntent.invalidateAndApply([&] {
        projection::cancelNextStructureAnchorRequest();
        detail::StructureSession::getInstance().clearLoaded(std::move(status));
    });

    // Drain the active projection before dropping conversion lookup caches.
    // The cached Block pointers refer to the engine registry, not cache-owned
    // blocks; keeping that ownership distinction explicit matters at teardown.
    projection::disable();
    resetJavaBlockMappingCache();
}

} // namespace

void resetWorldSession() {
    radialKey = 0;
    pendingRadial = input::RadialAction::None;
    previousLayerMode = LayerDisplayMode::UpToCurrent;
    gRegionSourceCache.reset();
    clearProjectionSession(i18n::Message{i18n::TextKey::StatusWorldExited});
    // A world edit plan and its journal belong to the world that produced them.
    // Dropping them here means a stale plan can never be applied to the next
    // world, and an undo can never restore a block into a different save.
    worldedit::reset();
    uiState().resetWorldSession();
    schematic::reset();
}

void shutdownPendingStructureLoad() {
    gRegionSourceCache.reset();
    gLoadIntent.begin();
    gQueuedStructureLoad.reset();
    if (!gPendingStructureLoad) return;

    auto pending = app::takePendingValue(gPendingStructureLoad);
    app::invokeNativeCallback([&] {
        if (pending.future.valid()) {
            pending.future.wait();
            auto const result = pending.future.get();
            if (!result.error.empty()) {
                app::reportNativeCallbackFailure("structure load shutdown", result.error.c_str());
            }
        }
    }, [](char const* reason) noexcept {
        app::reportNativeCallbackFailure("structure load shutdown", reason);
    });
}

void clear(bool preserveQueuedVerification) {
    schematic::retireActiveProjection(preserveQueuedVerification);
    clearProjectionSession(i18n::Message{i18n::TextKey::StatusProjectionClosed});
    uiState().clearMaterials();
}

} // namespace lholo::structure
