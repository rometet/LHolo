// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "ui/MenuController.h"
#include "overlay/BlockIconGpu.h"
#include "overlay/NativeMaterialIconGpu.h"

#include "place/PlaceHelper.h"
#include "place/NativeInventorySwap.h"
#include "place/FastPlacementSession.h"
#include "place/EasyPlaceTelemetry.h"
#include "projection/Projection.h"
#include "projection/core/ComparisonStyle.h"
#include "structure/StructurePaths.h"
#include "structure/StructureLoader.h"
#include "structure/MaterialTracker.h"
#include "structure/ClientOnlyGrab.h"
#include "structure/StructureSession.h"
#include "structure/ProjectionEditRuntime.h"
#include "structure/ProjectionEditSave.h"
#include "sync/client/SyncClient.h"
#include "sync/client/ClientPacketAdapter.h"
#include "structure/StructureUiState.h"
#include "structure/capture/StructureCapture.h"
#include "structure/formats/StructureFormatLoaders.h"
#include "ui/FileDialog.h"
#include "ui/MaterialSaveDialog.h"
#include "ui/FluentTheme.h"
#include "ui/HotkeyFormat.h"
#include "ui/LHoloMenu.h"
#include "ui/MenuRoutePresentation.h"
#include "ui/ProjectionEditModelBinding.h"
#include "overlay/CompanionBridge.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include <Windows.h>

#include "imgui.h"

namespace lholo::ui {
namespace {

auto& uiState() {
    return structure::detail::StructureUiState::getInstance();
}

std::array<char, StructurePathUtf8Capacity> gPathBuffer{};
bool                   gPathInitialized{};
MenuPage               gActivePage{MenuPage::Projection};
int                    gSchematicsTab{0};
auto gVerifierView = std::make_shared<VerifierViewState>();
auto gMaterialsView = std::make_shared<MaterialsViewState>();
auto gSharedEditView = std::make_shared<SharedEditViewState>();
auto gSharedMutationGuard = std::make_shared<SharedMutationGuard>();
// Projection-edit draft. Owned here, not by the per-frame MenuModel, so the
// XYZ/block id the user is typing survives the model rebuild on every frame.
auto gProjectionEditDraft = std::make_shared<ProjectionEditDraft>();

struct HotkeyDefinition { HotkeyId id; i18n::TextKey label; };
constexpr std::array<HotkeyDefinition, input::kHotkeyCount> kHotkeyDefinitions{{
    {HotkeyId::Gui, i18n::TextKey::HotkeyOpenMenu},
    {HotkeyId::MoveLeft, i18n::TextKey::HotkeyMoveLeft},
    {HotkeyId::MoveRight, i18n::TextKey::HotkeyMoveRight},
    {HotkeyId::MoveForward, i18n::TextKey::HotkeyMoveForward},
    {HotkeyId::MoveBackward, i18n::TextKey::HotkeyMoveBackward},
    {HotkeyId::MoveUp, i18n::TextKey::HotkeyMoveUp},
    {HotkeyId::MoveDown, i18n::TextKey::HotkeyMoveDown},
    {HotkeyId::LayerIncrease, i18n::TextKey::HotkeyLayerIncrease},
    {HotkeyId::LayerDecrease, i18n::TextKey::HotkeyLayerDecrease},
    {HotkeyId::LoadProjection, i18n::TextKey::HotkeyLoadProjection},
    {HotkeyId::CloseProjection, i18n::TextKey::HotkeyCloseProjection},
    {HotkeyId::ToggleManualPlacement, i18n::TextKey::HotkeyToggleManualPlace},
    {HotkeyId::OpenPlaced, i18n::TextKey::HotkeyOpenPlaced},
    {HotkeyId::OpenFiles, i18n::TextKey::HotkeyOpenFiles},
    {HotkeyId::OpenVerification, i18n::TextKey::HotkeyOpenVerification},
    {HotkeyId::OpenMaterials, i18n::TextKey::HotkeyOpenMaterials},
    {HotkeyId::ToggleEasyPlace, i18n::TextKey::HotkeyToggleEasyPlace},
    {HotkeyId::ToggleRangePlace, i18n::TextKey::HotkeyToggleRangePlace},
    {HotkeyId::ToggleEasyPlaceMulti, i18n::TextKey::HotkeyToggleEasyPlaceMulti}
}};

} // namespace

MenuModel buildStructureMenuModel(float effectiveUiScale) {
    MenuModel model;
    model.verifierView = gVerifierView;
    model.materialsView = gMaterialsView;
    model.materialExport = io::materialExportJob().poll();
    auto& session = structure::detail::StructureSession::getInstance();
    auto const sessionSnapshot = session.snapshot();
    auto const hud = uiState().hud();
    model.page = gActivePage;
    model.pathBuffer = gPathBuffer.data();
    model.pathBufferSize = gPathBuffer.size();
    model.blockOpeningInput = uiState().openingInputBlocked();
    model.uiScale = effectiveUiScale;
    auto const currentLanguage = i18n::language();
    model.language = i18n::isValidLanguage(currentLanguage)
        ? static_cast<int>(currentLanguage) : 0;
    auto const captureSnapshot = structure::capture::getSnapshot();
    model.capture.mode = static_cast<int>(captureSnapshot.draft.mode);
    model.captureRevision = captureSnapshot.revision;
    model.capture.includeEntities = captureSnapshot.draft.includeEntities;
    model.captureWorldAvailable = captureSnapshot.worldAvailable;
    model.captureStatus = captureSnapshot.status;
    if (captureSnapshot.draft.first) {
        auto const& point = *captureSnapshot.draft.first;
        model.capture.first = {true, point.x, point.y, point.z};
    }
    if (captureSnapshot.draft.second) {
        auto const& point = *captureSnapshot.draft.second;
        model.capture.second = {true, point.x, point.y, point.z};
    }
    model.layerAxis = structure::toInt(sessionSnapshot.transform.layerAxis);
    model.status = sessionSnapshot.status;
    model.schematic = structure::schematic::snapshot();
    {
        auto const syncSession = sync::SyncClient::instance().snapshot();
        model.syncAvailable = syncSession.available;
        model.syncRole = static_cast<int>(syncSession.role);
        model.syncServerVersion = syncSession.serverVersion;
        model.sharedItems = sync::SyncClient::instance().catalogItems();
        // The tab and the page are controller-owned UI state: re-apply them to
        // every freshly built per-frame model (captured back after rendering).
        model.schematicsTab = gSchematicsTab;
        gSharedMutationGuard->resetForSession(syncSession.epoch);
        model.sharedMutationGuard = gSharedMutationGuard;
        model.sharedEditView = gSharedEditView;
        model.syncEditPhase = static_cast<int>(syncSession.editPhase);
        model.syncEditPlacementId = syncSession.editPlacementId.toString();
        model.syncEditMessage = syncSession.editMessage;
        // Keep the draft only while the editor is open on the same placement;
        // reaching idle/applied or retargeting discards it.
        if (!keepDraft(*gSharedEditView, syncSession.editPhase, syncSession.editPlacementId)) {
            gSharedEditView->clear();
        }
    }
    model.regionRows.clear();
    model.regionSupportsCustom=sessionSnapshot.loaded
        && sessionSnapshot.loaded->sourceRegions.size()==1
        && sessionSnapshot.loaded->sourceRegions.front().name=="main"
        && sessionSnapshot.loaded->regionRenderBlocks.empty();
    // Region definitions are from the current selected/loaded placement, never
    // a stale file while a different placement is being asynchronously loaded.
    if(sessionSnapshot.loaded && model.schematic.activeProjectionAvailable) {
        auto const& regions=sessionSnapshot.loaded->sourceRegions.empty()
            ? sessionSnapshot.loaded->regions : sessionSnapshot.loaded->sourceRegions;
        model.regionRows.reserve(regions.size());
        for(auto const& r:regions)
            model.regionRows.push_back({r.name,r.x,r.y,r.z,r.sizeX,r.sizeY,r.sizeZ});
        if(model.regionSupportsCustom){
            auto const* selected=structure::selectedPlacement(model.schematic.session.document);
            if(selected)for(auto const& r:selected->regions)if(r.area)
                model.regionRows.push_back({r.name,r.area->x,r.area->y,r.area->z,
                    r.area->sizeX,r.area->sizeY,r.area->sizeZ,true});
        }
    }
    if(sessionSnapshot.loaded) { model.sizeX=sessionSnapshot.loaded->sizeX;model.sizeY=sessionSnapshot.loaded->sizeY;model.sizeZ=sessionSnapshot.loaded->sizeZ; }
    // Projection editing state. The overlay is bound to the loaded generation,
    // so a stale model is reported as unavailable rather than as an empty edit.
    model.editCount=structure::edit::editCount();
    model.editCanUndo=structure::edit::canUndo();
    model.editCanRedo=structure::edit::canRedo();
    model.editUndoLabel=structure::edit::nextUndoLabel().value_or(std::string{});
    model.editRedoLabel=structure::edit::nextRedoLabel().value_or(std::string{});
    // The typed XYZ/block id lives in the controller-owned draft. Bind it to the
    // published generation/path/world so an intentional source or world change
    // resets it, while a plain frame rebuild (or this draft's own Apply) keeps
    // what the user typed.
    if (sessionSnapshot.loaded) {
        auto const view = structure::capture::getClientViewSnapshot();
        gProjectionEditDraft->synchronize(
            sessionSnapshot.loaded->generation,
            structure::detail::pathToUtf8(sessionSnapshot.loaded->sourcePath),
            view ? view->worldEpoch : 0);
    } else {
        gProjectionEditDraft->clear();
    }
    publishToModel(*gProjectionEditDraft, model);
    // Saving writes the *applied* projection, so it is offered only when a
    // structure is loaded and the overlay holds no unapplied edit.
    model.editCanSave = static_cast<bool>(sessionSnapshot.loaded) && model.editCount == 0;
    model.hasLoadedStructure = static_cast<bool>(sessionSnapshot.loaded);
    model.hasSavedProjection = sessionSnapshot.saved.available;
    model.savedAnchorX = sessionSnapshot.saved.anchorX;
    model.savedAnchorY = sessionSnapshot.saved.anchorY;
    model.savedAnchorZ = sessionSnapshot.saved.anchorZ;
    model.maxLayerY = sessionSnapshot.maxLayerY;
    model.maxLayerX = sessionSnapshot.maxLayerX;
    model.materialCount = sessionSnapshot.loaded
        ? static_cast<int>(sessionSnapshot.loaded->materialCount) : 0;
    model.structureBoundsEnabled = projection::getStructureBoundsEnabled();
    model.regionBoundsEnabled = projection::getRegionBoundsEnabled();
    model.correctionSeeThrough = projection::getCorrectionSeeThrough();
    model.missingSeeThrough = projection::getMissingSeeThrough();
    auto const placementModes = place::getPlacementModes();
    auto const desiredMode=place::desiredPlacementMode();
    model.easyPlaceEnabled = desiredMode==place::PlacementMode::Easy;
    model.easyPlaceMultiEnabled = desiredMode==place::PlacementMode::EasyMulti;
    model.manualPlace = desiredMode==place::PlacementMode::Manual;
    model.rangeEnabled = desiredMode==place::PlacementMode::Range;
    model.placementRuntimeReady = place::placementRuntimeReady();
    model.placementModeActive=place::placementMode()==desiredMode;
    model.placementStopReason=place::placementStopReasonJa(desiredMode);
    auto const swapFailure=place::detail::native_inventory_swap::failureSnapshot();
    if(swapFailure.pending&&(desiredMode==place::PlacementMode::Easy
        || desiredMode==place::PlacementMode::EasyMulti)) {
        if(!model.placementStopReason.empty())model.placementStopReason+="\n";
        model.placementStopReason+="インベントリ交換の同期確認待ちです。自動設置は停止中です。";
    }
    model.placementModesRevision = placementModes.revision;
    model.experimentalConsent = structure::experimentalConsentGiven();
    model.clientOnlyGrabEnabled=structure::detail::clientOnlyGrabEnabled();
    model.clientOnlyGrabModifiers=structure::detail::clientOnlyGrabModifiers();
    model.materialHudEnabled = structure::materialHudEnabled();
    model.materialHudPosition = std::clamp(structure::materialHudPosition(), 0, 3);
    model.manualPlacementAllowedItems = place::getManualPlacementAllowedItems();
    model.placementRadius = place::getPlacementRadius();
    model.easyPlaceColumnDepth = place::getEasyPlaceColumnDepth();
    model.fastRestriction = place::fast::restriction.load();
    model.fastRetain = place::fast::retain.load();
    model.easyPlaceMaxPerTick = place::getEasyPlaceMaxPerTick();
    // Non-destructive telemetry read. peek() never resets the counters, so
    // opening the page cannot hide the next periodic log line.
    {
        auto const stats = place::telemetry::counters().peek();
        using E = place::telemetry::Event;
        using S = place::telemetry::Stage;
        model.easyPlaceStatsAvailable = true;
        model.easyPlaceTicks = stats.count(E::Tick);
        model.easyPlaceSent = stats.count(E::PacketSent);
        model.easyPlaceNativeTrue = stats.count(E::NativeReturnedTrue);
        model.easyPlaceNativeFalse = stats.count(E::NativeReturnedFalse);
        model.easyPlaceRejected = stats.count(E::DispatchRejected);
        model.easyPlaceNoMaterial = stats.count(E::NoMaterial);
        model.easyPlaceNoTarget = stats.count(E::NoTarget);
        model.easyPlacePlanRejected = stats.count(E::PlanRejected);
        model.easyPlaceSuppressed = stats.count(E::Suppressed);
        model.easyPlaceStairDrift = stats.count(E::StairRotationDrift);
        model.easyPlaceSwapBlocked = stats.count(E::InventorySwapBlocked);
        model.easyPlaceTickAvgUs = stats.averageUs(S::Tick);
        model.easyPlaceTickMaxUs = stats.maximumUs(S::Tick);
        model.easyPlaceRayAvgUs = stats.averageUs(S::Ray);
        model.easyPlaceRayMaxUs = stats.maximumUs(S::Ray);
        model.easyPlacePlanAvgUs = stats.averageUs(S::Plan);
        model.easyPlacePlanMaxUs = stats.maximumUs(S::Plan);
    }
    model.autoPlacementBreakCooldownSeconds = place::getAutoPlacementBreakCooldownSeconds();
    model.offsetX = sessionSnapshot.transform.offsetX;
    model.offsetY = sessionSnapshot.transform.offsetY;
    model.offsetZ = sessionSnapshot.transform.offsetZ;
    model.rotation = std::clamp(sessionSnapshot.transform.rotation, 0, 3);
    model.mirror = std::clamp(sessionSnapshot.transform.mirror, 0, 2);
    model.opacity = projection::getOpacity();
    model.correctionFillOpacity = projection::getCorrectionFillOpacity();
    model.correctionOutlineOpacity = projection::getCorrectionOutlineOpacity();
    model.comparisonStrength = projection::getComparisonStrength();
    model.correctionOutlineWidth = projection::getCorrectionOutlineWidth();
    model.layerDisplayMode = structure::toInt(sessionSnapshot.transform.layerDisplayMode);
    model.displayLayer = std::clamp(
        sessionSnapshot.transform.displayLayer, 0,
        model.layerAxis == structure::toInt(structure::LayerAxis::Material)
            ? std::max(0, model.materialCount - 1)
            : (sessionSnapshot.loaded ? structure::detail::maxLayerFor(*sessionSnapshot.loaded,sessionSnapshot.transform.layerAxis,sessionSnapshot.transform.rotation) : 0)
    );
    model.hudEnabled = hud.enabled;
    model.hudPosition = std::clamp(hud.position, 0, 3);
    model.hudShowFileName = hud.showFileName;
    model.hudShowLayer = hud.showLayer;
    model.hudShowOverallProgress = hud.showOverallProgress;
    model.hudShowProgress = hud.showProgress;
    model.hudShowWrongState = hud.showWrongState;
    model.hudShowWrongType = hud.showWrongType;
    model.hudShowExtraBlocks = hud.showExtraBlocks;
    model.hudShowProjectedBlockName = hud.showProjectedBlockName;
    model.projectionOffsetWheelEnabled = uiState().projectionOffsetWheelEnabled();
    model.projectionOffsetModifiers = static_cast<int>(uiState().projectionOffsetModifiers());
    model.directMenuRoutesReady=uiState().nativeTextInputHooksReady();
    std::size_t rowIndex = 0;
    // Presentation order only: the four placement toggles sit together even
    // though the Easy/Range slots are appended to HotkeyId for ABI stability.
    static constexpr std::array<std::size_t, input::kHotkeyCount> kHotkeyDisplayOrder{
        input::hotkeyIndex(input::HotkeyId::Gui),
        input::hotkeyIndex(input::HotkeyId::MoveLeft),
        input::hotkeyIndex(input::HotkeyId::MoveRight),
        input::hotkeyIndex(input::HotkeyId::MoveForward),
        input::hotkeyIndex(input::HotkeyId::MoveBackward),
        input::hotkeyIndex(input::HotkeyId::MoveUp),
        input::hotkeyIndex(input::HotkeyId::MoveDown),
        input::hotkeyIndex(input::HotkeyId::LayerIncrease),
        input::hotkeyIndex(input::HotkeyId::LayerDecrease),
        input::hotkeyIndex(input::HotkeyId::LoadProjection),
        input::hotkeyIndex(input::HotkeyId::CloseProjection),
        input::hotkeyIndex(input::HotkeyId::ToggleManualPlacement),
        input::hotkeyIndex(input::HotkeyId::ToggleEasyPlace),
        input::hotkeyIndex(input::HotkeyId::ToggleEasyPlaceMulti),
        input::hotkeyIndex(input::HotkeyId::ToggleRangePlace),
        input::hotkeyIndex(input::HotkeyId::OpenPlaced),
        input::hotkeyIndex(input::HotkeyId::OpenFiles),
        input::hotkeyIndex(input::HotkeyId::OpenVerification),
        input::hotkeyIndex(input::HotkeyId::OpenMaterials)
    };
    static_assert(kHotkeyDisplayOrder.size() == input::kHotkeyCount,
        "every hotkey slot needs exactly one display row");
    static_assert([] {
        std::array<bool, input::kHotkeyCount> seen{};
        for (auto const index : kHotkeyDisplayOrder) {
            if (index >= input::kHotkeyCount || seen[index]) return false;
            seen[index] = true;
        }
        return true;
    }(), "hotkey display order must list every slot once");
    for (auto const definitionIndex : kHotkeyDisplayOrder) {
        auto const& definition = kHotkeyDefinitions[definitionIndex];
        auto const binding = uiState().hotkey(static_cast<std::size_t>(definition.id));
        auto& row = model.hotkeys[rowIndex++];
        row.id = definition.id;
        row.label = i18n::tr(definition.label);
        row.display = hotkeyChordName(binding.modifiers, binding.key);
        row.capturing = binding.capturing;
        if(auto const conflict=uiState().firstHotkeyConflict(static_cast<std::size_t>(definition.id))) {
            // Report every collision, not only the direct-route ones: two
            // ordinary bindings on the same chord make the later handler
            // unreachable, and the page must not pretend both work.
            row.conflict=i18n::tr(kHotkeyDefinitions[*conflict].label);
            row.conflictDirect=input::isDirectMenuHotkey(static_cast<std::size_t>(definition.id))
                || input::isDirectMenuHotkey(*conflict);
        }
        row.reserved=input::isDirectMenuHotkey(static_cast<std::size_t>(definition.id)) && binding.key==VK_F11;
    }
    auto const [materials,visible]=uiState().materialLedgerViews();
    if(sessionSnapshot.loaded && materials && materials->scope.generation==sessionSnapshot.loaded->generation)
        model.materialWholeList=materials;
    if(sessionSnapshot.loaded && visible && visible->scope.generation==sessionSnapshot.loaded->generation)
        model.materialVisibleList=visible;
    model.materialHudWhole=uiState().materialHudWhole();
    model.materialList=(model.materialsView && model.materialsView->visibleScope && model.materialVisibleList)
        ? model.materialVisibleList : model.materialWholeList;
    return model;
}

void applyStructureMenuModel(MenuModel& model, float effectiveUiScale) {
    bool changed = false;
    auto& session = structure::detail::StructureSession::getInstance();
    auto const languageCount = i18n::languages().size();
    if (languageCount != 0) {
        auto const languageIndex = static_cast<std::size_t>(std::clamp(
            model.language,
            0,
            static_cast<int>(languageCount - 1)
        ));
        auto const language = static_cast<i18n::Language>(languageIndex);
        if (language != i18n::language()) {
            i18n::setLanguage(language);
            changed = true;
        }
    }
    if (std::abs(model.uiScale - effectiveUiScale) > 0.001f) {
        auto const scale = std::clamp(model.uiScale, 1.0f, 5.0f);
        if (std::abs(uiState().hud().uiScale - scale) > 0.001f)
            changed = uiState().setUiScale(scale) || changed;
    }
    if (projection::getStructureBoundsEnabled() != model.structureBoundsEnabled) {
        projection::setStructureBoundsEnabled(model.structureBoundsEnabled);
        changed = true;
    }
    if (projection::getRegionBoundsEnabled() != model.regionBoundsEnabled) {
        projection::setRegionBoundsEnabled(model.regionBoundsEnabled);
        changed = true;
    }
    if (projection::getCorrectionSeeThrough() != model.correctionSeeThrough) {
        projection::setCorrectionSeeThrough(model.correctionSeeThrough);
        changed = true;
    }
    if (projection::getMissingSeeThrough() != model.missingSeeThrough) {
        projection::setMissingSeeThrough(model.missingSeeThrough);
        changed = true;
    }
    if (structure::detail::clientOnlyGrabEnabled()!=model.clientOnlyGrabEnabled) {
        structure::detail::setClientOnlyGrabEnabled(model.clientOnlyGrabEnabled);
        changed=true;
    }
    if (structure::detail::clientOnlyGrabModifiers()!=model.clientOnlyGrabModifiers) {
        structure::detail::setClientOnlyGrabModifiers(model.clientOnlyGrabModifiers);
        changed=true;
    }
    // Assisted-placement routes are mutually exclusive and the selected one is
    // a persisted preference, so an effective mode change must be saved. The
    // revision check still rejects a stale frame that could resurrect a mode
    // the hotkey path has already changed.
    auto const modeBefore = place::desiredPlacementMode();
    auto const effectiveBefore=place::placementMode();
    auto const requestedMode=place::modeFromFlags(
        model.easyPlaceEnabled,model.rangeEnabled,model.manualPlace,model.easyPlaceMultiEnabled);
    if(model.placementModeDirty) {
        // An explicit combo choice also records Off and unavailable desired
        // routes; a per-frame no-op snapshot must not erase a pending restore.
        (void)place::setPlacementMode(requestedMode);
        auto const reason=place::placementStopReasonJa(requestedMode);
        if(!reason.empty())model.status=reason;
        model.placementModeDirty=false;
    } else {
        (void)place::applyPlacementModes({model.easyPlaceEnabled, model.manualPlace,
            model.rangeEnabled, model.easyPlaceMultiEnabled,
            model.placementModesRevision});
    }
    if(place::desiredPlacementMode()!=modeBefore
        || place::placementMode()!=effectiveBefore)changed=true;
    changed = place::setManualPlacementAllowedItems(model.manualPlacementAllowedItems) || changed;
    if (place::fast::restriction!=model.fastRestriction || place::fast::retain!=model.fastRetain) {
        place::fast::restriction=std::clamp(model.fastRestriction,0,3);
        place::fast::retain=model.fastRetain;
        changed=true;
    }
    auto const maxPerTick = std::clamp(model.easyPlaceMaxPerTick, 1, 4);
    if (place::getEasyPlaceMaxPerTick() != maxPerTick) {
        place::setEasyPlaceMaxPerTick(maxPerTick);
        changed = true;
    }
    auto const columnDepth = std::clamp(model.easyPlaceColumnDepth, 1, 4);
    if (place::getEasyPlaceColumnDepth() != columnDepth) {
        place::setEasyPlaceColumnDepth(columnDepth);
        changed = true;
    }
    auto const radius = std::clamp(model.placementRadius, 1, 4);
    if (place::getPlacementRadius() != radius) {
        place::setPlacementRadius(radius);
        changed = true;
    }
    auto const breakCooldown = std::clamp(model.autoPlacementBreakCooldownSeconds, 0, 60);
    if (place::getAutoPlacementBreakCooldownSeconds() != breakCooldown) {
        place::setAutoPlacementBreakCooldownSeconds(breakCooldown);
        changed = true;
    }
    changed = session.setOffsetX(model.offsetX) || changed;
    changed = session.setOffsetY(model.offsetY) || changed;
    changed = session.setOffsetZ(model.offsetZ) || changed;
    changed = session.setRotation(std::clamp(model.rotation, 0, 3)) || changed;
    changed = session.setMirror(std::clamp(model.mirror, 0, 2)) || changed;

    auto const opacity = std::clamp(model.opacity, 0.0f, 1.0f);
    if (std::abs(projection::getOpacity() - opacity) > 0.0001f) {
        projection::setOpacity(opacity);
        changed = true;
    }
    auto const fill = std::clamp(model.correctionFillOpacity, 0.0f, 1.0f);
    if (std::abs(projection::getCorrectionFillOpacity() - fill) > 0.0001f) {
        projection::setCorrectionFillOpacity(fill);
        changed = true;
    }
    auto const outline = std::clamp(model.correctionOutlineOpacity, 0.0f, 1.0f);
    if (std::abs(projection::getCorrectionOutlineOpacity() - outline) > 0.0001f) {
        projection::setCorrectionOutlineOpacity(outline);
        changed = true;
    }
    auto const layerAxis = structure::layerAxisFromInt(model.layerAxis);
    auto const strength = projection::detail::normalizeComparisonStrength(model.comparisonStrength);
    if (std::abs(projection::getComparisonStrength() - strength) > 0.0001f) {
        projection::setComparisonStrength(strength);
        changed = true;
    }
    auto const width = projection::detail::normalizeCorrectionOutlineWidth(model.correctionOutlineWidth);
    if (std::abs(projection::getCorrectionOutlineWidth() - width) > 0.0001f) {
        projection::setCorrectionOutlineWidth(width);
        changed = true;
    }
    changed = session.setLayerAxis(layerAxis) || changed;
    changed = session.setLayerDisplayMode(
        structure::layerDisplayModeFromInt(model.layerDisplayMode)
    ) || changed;
    auto const sessionSnapshot = session.snapshot();
    auto const displayMax = layerAxis == structure::LayerAxis::Material
        ? std::max(0, static_cast<int>(sessionSnapshot.loaded
            ? sessionSnapshot.loaded->materialCount : 0) - 1)
        : (sessionSnapshot.loaded ? structure::detail::maxLayerFor(*sessionSnapshot.loaded,layerAxis,sessionSnapshot.transform.rotation) : 0);
    changed = session.setDisplayLayer(std::clamp(model.displayLayer, 0, displayMax)) || changed;
    auto hud = uiState().hud();
    hud.enabled = model.hudEnabled;
    hud.position = std::clamp(model.hudPosition, 0, 3);
    hud.showFileName = model.hudShowFileName;
    hud.showLayer = model.hudShowLayer;
    hud.showOverallProgress = model.hudShowOverallProgress;
    hud.showProgress = model.hudShowProgress;
    hud.showWrongState = model.hudShowWrongState;
    hud.showWrongType = model.hudShowWrongType;
    hud.showExtraBlocks = model.hudShowExtraBlocks;
    hud.showProjectedBlockName = model.hudShowProjectedBlockName;
    changed = uiState().applyHud(hud) || changed;
    // The projection-offset wheel gesture is an input preference: the switch is
    // edited on the Projection page and its required modifier chord on the
    // Hotkeys page. Both are persisted like any other binding.
    changed = uiState().setProjectionOffsetWheelEnabled(
        model.projectionOffsetWheelEnabled) || changed;
    changed = uiState().setProjectionOffsetModifiers(
        static_cast<unsigned int>(std::clamp(model.projectionOffsetModifiers, 0, 7))) || changed;
    if (structure::materialHudEnabled() != model.materialHudEnabled) {
        structure::setMaterialHudEnabled(model.materialHudEnabled);
        changed = true;
    }
    auto const materialPosition = std::clamp(model.materialHudPosition, 0, 3);
    if (structure::materialHudPosition() != materialPosition) {
        structure::setMaterialHudPosition(materialPosition);
        changed = true;
    }
    structure::capture::Draft captureDraft;
    captureDraft.mode = static_cast<structure::capture::CaptureMode>(
        std::clamp(model.capture.mode, 0, 1)
    );
    captureDraft.includeEntities = model.capture.includeEntities;
    if (model.capture.first.set) {
        captureDraft.first = structure::capture::Point{
            model.capture.first.x, model.capture.first.y, model.capture.first.z
        };
    }
    if (model.capture.second.set) {
        captureDraft.second = structure::capture::Point{
            model.capture.second.x, model.capture.second.y, model.capture.second.z
        };
    }
    structure::capture::updateDraft(captureDraft, model.captureRevision);
    if (changed) structure::saveSettings();
}

MenuActions buildStructureMenuActions(bool& refreshModel, std::uint64_t captureRevision) {
    MenuActions actions;
    actions.refreshSchematics = [&refreshModel] { structure::schematic::refreshFiles(); refreshModel=true; };
    actions.refreshShared = [] { sync::SyncClient::instance().enqueueRefresh(); };
    actions.loadShared = [](sync::Uuid const& id) {
        sync::SyncClient::instance().enqueueUi([id] {
            std::string status;
            auto& client = sync::SyncClient::instance();
            if (!client.loadSharedPlacement(id, status)) {
                sync::syncLogWarn("LHolo sync: shared Load failed: " + status);
            }
        });
    };
    actions.downloadShared = [](sync::Uuid const& id) {
        sync::SyncClient::instance().enqueueUi([id] {
            std::string status;
            // Explicit file refresh: download even when already cached, never project.
            (void)sync::SyncClient::instance().requestDownload(id, status, false, true);
        });
    };
    actions.editShared = [](sync::Uuid const& id) {
        sync::SyncClient::instance().enqueueUi([id] {
            std::string status;
            auto& client = sync::SyncClient::instance();
            for (auto const& item : client.catalogItems()) {
                if (item.placementId == id) {
                    // Seed the draft only when the request is accepted so the
                    // panel never shows values the server refused to lock.
                    if (client.requestEdit(id, item.revision, status)) {
                        gSharedEditView->beginFrom(item);
                    }
                    return;
                }
            }
        });
    };
    actions.deleteShared = [](sync::Uuid const& id) {
        sync::SyncClient::instance().enqueueUi([id] {
            std::string status;
            auto& client = sync::SyncClient::instance();
            for (auto const& item : client.catalogItems()) {
                if (item.placementId == id) {
                    client.requestDelete(id, item.revision, status);
                    return;
                }
            }
        });
    };
    actions.commitSharedEdit = [](sync::Uuid const& id) {
        sync::SyncClient::instance().enqueueUi([id] {
            std::string status;
            auto const items = sync::SyncClient::instance().catalogItems();
            auto const found = std::find_if(items.begin(), items.end(), [&](auto const& item) {
                return item.placementId == id;
            });
            if (found == items.end() || !gSharedEditView->editing(id)) {
                return;
            }
            // The catalog entry supplies the fields the draft does not own.
            sync::SyncClient::instance().commitEdit(id, gSharedEditView->applyTo(*found), status);
        });
    };
    actions.cancelSharedEdit = [](sync::Uuid const& id) {
        sync::SyncClient::instance().enqueueUi([id] {
            sync::SyncClient::instance().cancelEdit(id);
            gSharedEditView->clear();
        });
    };
    actions.shareLocalPlacement = [] {
        sync::SyncClient::instance().enqueueUi([] {
            std::string status;
            auto const snapshot = structure::schematic::snapshot();
            if (snapshot.session.document.selected != 0) {
                sync::SyncClient::instance().requestShare(snapshot.session.document.selected, status);
            }
        });
    };
    actions.importSavedSchematic = [&refreshModel] { structure::schematic::importSavedProjection(); refreshModel=true; };
    actions.placeSchematic = [&refreshModel](auto const& file) { structure::schematic::place(file); refreshModel=true; };
    actions.selectPlacement = [&refreshModel](auto id) { structure::schematic::select(id); refreshModel=true; };
    actions.selectRegion = [&refreshModel](auto id,auto const& name) {
        structure::schematic::chooseRegion(id,name);refreshModel=true;
    };
    actions.deletePlacement = [&refreshModel](auto id) { structure::schematic::erase(id); refreshModel=true; };
    actions.movePlacementToFeet = [&refreshModel](auto id) { structure::schematic::moveToFeet(id); refreshModel=true; };
    actions.movePlacementToSourceOrigin = [&refreshModel](auto id) {
        structure::schematic::moveToSourceOrigin(id);refreshModel=true;
    };
    actions.editPlacement = [&refreshModel](auto const& p,auto revision) { structure::schematic::edit(p,revision); refreshModel=true; };
    // Projection editing (LH-03/04/05). Each action mutates only the pending
    // overlay; nothing reaches the projection until editCommit republishes the
    // structure as a new generation.
    actions.editSetCell = [&refreshModel](structure::Cell cell,std::string const& block) {
        structure::edit::setCell(cell,block);refreshModel=true;
    };
    actions.editEraseCell = [&refreshModel](structure::Cell cell) {
        structure::edit::eraseCell(cell);refreshModel=true;
    };
    actions.editFillBox = [&refreshModel](structure::Cell minimum,structure::Cell maximum,std::string const& block) {
        structure::edit::fillBox(minimum,maximum,block);refreshModel=true;
    };
    actions.editReplaceAll = [&refreshModel](std::string const& from,std::string const& to) {
        structure::edit::replaceAll(from,to);refreshModel=true;
    };
    actions.editApplySelection = [&refreshModel](std::vector<structure::Cell> const& cells,std::string const& block) {
        structure::edit::applySelection(cells,block);refreshModel=true;
    };
    actions.editUndo = [&refreshModel] { structure::edit::undo();refreshModel=true; };
    actions.editRedo = [&refreshModel] { structure::edit::redo();refreshModel=true; };
    actions.editCommit = [&refreshModel] {
        if(structure::edit::commit()) {
            // The published structure changed generation, so the projection must
            // rebuild from the new cell set rather than reuse cached meshes.
            structure::detail::invalidateMaterialList();
            // This draft's own Apply keeps the typed values: the user is still
            // editing the same blueprint, only its generation moved.
            gProjectionEditDraft->adoptGeneration(structure::edit::generation());
        }
        refreshModel=true;
    };
    actions.editDiscard = [&refreshModel] {
        structure::edit::bindToLoaded();refreshModel=true;
    };
    // LH-05 save. The dialog runs first so a cancelled dialog changes nothing;
    // the result is reported through the session status so it follows the
    // selected language and survives the next frame.
    actions.editSave = [&refreshModel] {
        auto const output = saveMcstructureFile();
        if (!output) return;
        std::string error;
        auto const result = structure::edit::saveLoadedStructure(*output, error);
        auto& session = structure::detail::StructureSession::getInstance();
        auto const fileName = structure::detail::pathToUtf8(output->filename());
        switch (result) {
        case structure::edit::SaveResult::Saved:
            session.setStatus(i18n::Message{i18n::TextKey::EditSaved, {fileName}});
            break;
        case structure::edit::SaveResult::NoStructure:
            session.setStatus(i18n::Message{i18n::TextKey::EditSaveNoStructure});
            break;
        case structure::edit::SaveResult::PendingEdits:
            session.setStatus(i18n::Message{i18n::TextKey::EditSavePending});
            break;
        case structure::edit::SaveResult::UnsupportedSource:
            session.setStatus(i18n::Message{i18n::TextKey::EditSaveUnsupported});
            break;
        case structure::edit::SaveResult::WriteFailed:
            session.setStatus(i18n::Message{i18n::TextKey::EditSaveFailed, {error}});
            break;
        }
        refreshModel = true;
    };
    actions.verifySchematic = [] { structure::schematic::verify(); };
    actions.cancelVerification = [] { structure::schematic::cancelVerification(); };
    actions.resetVerification = [] { structure::schematic::resetVerification(); };
    actions.clearMistakeTarget = [] { structure::schematic::clearMistakeTarget(); };
    actions.cycleMistake = [](auto filter) { structure::schematic::cycleMistake(filter); };
    actions.setMistakeFilter = [](auto filter) { structure::schematic::setMistakeFilter(filter); };
    actions.selectMistake = [](auto const& stamp, auto index) { (void)structure::schematic::selectMistake(stamp, index); };
    actions.browseStructure = [](std::string_view current) -> std::optional<std::string> {
        auto const selected = openStructureFile(structure::detail::pathFromUtf8(current));
        return selected ? std::optional<std::string>{structure::detail::pathToUtf8(*selected)}
                        : std::nullopt;
    };
    actions.loadStructure = [&refreshModel](std::string_view pathValue) {
        structure::requestStructureFileLoad(std::string{pathValue});
        // The actual .mcstructure publish may complete on a later frame after
        // background preparation. Rebuild the menu model now so status/input
        // changes are reflected immediately; subsequent frames read session
        // state normally.
        refreshModel = true;
    };
    actions.loadStructureAtSourceOrigin = [&refreshModel](std::string_view pathValue) {
        structure::requestStructureFileLoad(std::string{pathValue},true);
        refreshModel=true;
    };
    actions.restoreProjection = [&refreshModel] {
        structure::restoreSavedProjection();
        auto const savedPath =
            structure::detail::StructureSession::getInstance().savedProjection().structurePath;
        std::snprintf(gPathBuffer.data(), gPathBuffer.size(), "%s", savedPath.c_str());
        refreshModel = true;
    };
    actions.closeProjection = [&refreshModel] {
        structure::clear();
        // clear() freezes the active transform before releasing the loaded
        // structure; persist that restore snapshot while closing from the UI.
        structure::saveSettings();
        refreshModel = true;
    };
    actions.requestMaterials = [] { structure::requestMaterialList();uiState().requestMaterialAvailabilityRefresh(); };
    actions.setMaterialHudWhole = [&refreshModel](bool value){uiState().setMaterialHudWhole(value);refreshModel=true;};
    actions.ignoreMaterial = [&refreshModel](auto scope,auto const& key,bool ignored) {
        if(uiState().setMaterialIgnored(scope,key,ignored))refreshModel=true;
    };
    actions.clearIgnoredMaterials = [&refreshModel](auto scope) {
        if(uiState().clearMaterialIgnored(scope))refreshModel=true;
    };
    actions.exportMaterials = [](io::MaterialExportRequest request) {
        // Immutable click-time snapshot remains valid if the user loads another blueprint.
        auto const title=std::string{i18n::tr(i18n::TextKey::MaterialsExport)};
        auto const count=MultiByteToWideChar(CP_UTF8,0,title.data(),static_cast<int>(title.size()),nullptr,0);
        std::wstring wide(static_cast<std::size_t>(count),L'\0');
        MultiByteToWideChar(CP_UTF8,0,title.data(),static_cast<int>(title.size()),wide.data(),count);
        auto const format=request.format;
        (void)io::materialExportJob().start(std::move(request),[wide=std::move(wide),format](auto const& cancellation) {return saveMaterialFile(wide,cancellation,format);});
    };
    actions.beginHotkeyCapture = [](HotkeyId id) {
        uiState().beginHotkeyCapture(static_cast<std::size_t>(id));
    };
    actions.clearHotkey = [](HotkeyId id) {
        uiState().clearHotkey(static_cast<std::size_t>(id));
        structure::saveSettings();
    };
    actions.resetHotkey = [](HotkeyId id) {
        uiState().resetHotkey(static_cast<std::size_t>(id));
        structure::saveSettings();
    };
    actions.resetHotkeys = [] {
        // Also restores both gesture defaults (Alt+wheel enabled with Alt held,
        // Alt+right-click grab), matching StructureUiState::resetHotkeys.
        uiState().resetHotkeys();
        structure::resetHotkeyState();
        structure::saveSettings();
    };
    actions.resetCorrectionStyle = [] {
        projection::setCorrectionFillOpacity(0.15f);
        projection::setCorrectionOutlineOpacity(1.0f);
        projection::setComparisonStrength(projection::detail::DefaultComparisonStrength);
        projection::setCorrectionOutlineWidth(projection::detail::DefaultCorrectionOutlineWidth);
        structure::saveSettings();
    };
    actions.giveExperimentalConsent = [] {
        structure::setExperimentalConsentGiven(true);
        structure::saveSettings();
    };
    actions.usePlayerCapturePosition = [&refreshModel, captureRevision](CapturePointId point) {
        structure::capture::setPointFromPlayer(
            point == CapturePointId::First
                ? structure::capture::PointSlot::First
                : structure::capture::PointSlot::Second,
            captureRevision
        );
        refreshModel = true;
    };
    actions.clearCapture = [&refreshModel] {
        structure::capture::clear();
        refreshModel = true;
    };
    actions.exportCapture = [&refreshModel, captureRevision](CaptureDraftModel const& model) {
        auto const output = saveMcstructureFile();
        if (!output) return;
        structure::capture::Draft draft;
        draft.mode = static_cast<structure::capture::CaptureMode>(
            std::clamp(model.mode, 0, 1)
        );
        draft.includeEntities = model.includeEntities;
        if (model.first.set) {
            draft.first = structure::capture::Point{
                model.first.x, model.first.y, model.first.z
            };
        }
        if (model.second.set) {
            draft.second = structure::capture::Point{
                model.second.x, model.second.y, model.second.z
            };
        }
        structure::capture::exportStructure(draft, *output, captureRevision);
        refreshModel = true;
    };
    return actions;
}

void renderStructureMenu() {
    if (!structure::isGuiVisible()) {
        gSharedMutationGuard->lock(); // never leave shared editing unlocked across menu closes
        return;
    }
    auto route=input::MenuRoute::None;
    if(auto const intent=uiState().consumeMenuRoute()) {
        auto const view=structure::capture::getClientViewSnapshot();
        bool const interaction=ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive();
        bool applied{};
        if(input::directMenuForegroundMatches(intent->window,reinterpret_cast<std::uintptr_t>(GetForegroundWindow())) && !overlay::companion::isVisible())
            applied=structure::capture::publishMenuRouteIfCurrent(view,[&](auto const& current){
                if((current?current->worldEpoch:0)!=intent->worldEpoch)return false;
                return uiState().applyMenuRouteIfCurrent(*intent,interaction,[&]{
                    route=intent->route;gActivePage=menuPageForRoute(route,gActivePage);
                });
            });
        if(!applied)uiState().discardMenuRoute(*intent);
    }
    if(!structure::isGuiVisible()) { gSharedMutationGuard->lock(); return; }
    auto const displaySize = ImGui::GetIO().DisplaySize;
    auto const configuredScale = uiState().hud().uiScale;
    auto const effectiveScale = configuredScale > 0.0f
        ? std::clamp(configuredScale, 1.0f, 5.0f)
        : std::clamp(
            std::min(displaySize.x / 1920.0f, displaySize.y / 1080.0f), 1.0f, 5.0f
        );
    if (!gPathInitialized) {
        auto const lastPath = structure::detail::StructureSession::getInstance().lastPath();
        std::snprintf(
            gPathBuffer.data(),
            gPathBuffer.size(),
            "%s",
            lastPath.c_str()
        );
        gPathInitialized = true;
        // The file list was previously populated only after publishing a
        // projection (or clicking Refresh). First-time users could not find
        // an existing .lholo manifest before loading any schematic.
        structure::schematic::refreshFiles();
    }
    auto const metrics = calculateMetrics(displaySize, effectiveScale);
    applyFluentTheme(metrics);
    auto model = buildStructureMenuModel(effectiveScale);
    model.blockIcons=[](std::string_view block,std::string_view item){return overlay::blockIconGpu().lookup(block,item);};
    model.nativeMaterialIcons=[](std::string_view item,int aux){return overlay::nativeMaterialIconGpu().lookup(item,aux);};
    applyMenuRoutePresentation(model,route);
    if(route==input::MenuRoute::Materials) {
        structure::requestMaterialList();
    }
    bool refreshModel = false;
    auto const actions = buildStructureMenuActions(refreshModel, model.captureRevision);
    auto const previousPage=model.page;
    renderMenu(model, actions, metrics);
    // Copy the typed projection-edit values back into the controller-owned
    // draft. The model is rebuilt from scratch next frame, so without this the
    // XYZ/block id would reset between keystrokes. Only the values are copied:
    // the draft's blueprint identity stays what buildStructureMenuModel bound.
    captureFromModel(model, *gProjectionEditDraft);
    if(model.page==MenuPage::Materials && previousPage!=MenuPage::Materials)structure::requestMaterialList();
    uiState().setUiInteractionBlocked(ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive());
    gActivePage = model.page;
    gSchematicsTab = model.schematicsTab;
    if (!refreshModel) applyStructureMenuModel(model, effectiveScale);
    uiState().consumeOpeningInputBlockFrame();
    if (model.closeRequested) {
        uiState().setGuiVisible(false);
        uiState().setBlockGameInputUntil(GetTickCount64() + 180);
    }
}

} // namespace lholo::ui
