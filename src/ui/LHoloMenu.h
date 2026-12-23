// LHolo - Fluent-style menu
#pragma once
#include "input/RadialMenu.h"

#include "i18n/Translator.h"
#include "ui/FluentTheme.h"
#include "ui/BlockIcon.h"
#include "input/HotkeyTypes.h"
#include "input/MenuRoute.h"
#include "structure/SchematicRuntime.h"
#include "ui/VerifierViewState.h"
#include "ui/MaterialsViewState.h"
#include "io/MaterialExport.h"
#include "sync/common/SharedTypes.h"
#include "ui/SharedEditViewState.h"
#include "ui/SharedMutationGuard.h"
#include "ui/ProjectionEditDraft.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lholo::ui {

using HotkeyId = input::HotkeyId;

enum class MenuPage : std::uint8_t {
    Projection,
    CreateStructure,
    Transform,
    Render,
    Hud,
    Hotkeys,
    Interface,
    Experimental,
    Schematics,
    Verification,
    Materials,
    Count
};

// Derived from the trailing Count enumerator, matching HotkeyId/TextKey: adding
// a page anywhere above Count grows this and makes the navigation-label table
// in MenuPages.cpp fail its completeness assertion.
inline constexpr std::size_t kMenuPageCount = static_cast<std::size_t>(MenuPage::Count);

enum class CapturePointId : std::uint8_t { First, Second };

struct CapturePointModel {
    bool set{};
    int  x{};
    int  y{};
    int  z{};
};

struct CaptureDraftModel {
    int               mode{};
    CapturePointModel first;
    CapturePointModel second;
    bool              includeEntities{};
};

struct HotkeyRow {
    HotkeyId    id{};
    std::string label;
    std::string display;
    bool        capturing{};
    std::string conflict;
    // True when either side of the conflict is a direct menu route, whose
    // dedicated warning also explains that the route is disabled.
    bool        conflictDirect{};
    bool        reserved{};
};

struct MaterialRow {
    std::string displayName;
    // Language-table override for names with no in-game item; empty otherwise.
    std::optional<i18n::TextKey> nameKey;
    std::string typeName;
    std::uint64_t count{};
    int stackSize{64};
};

struct RegionRow {
    std::string name;
    int x{},y{},z{},sizeX{},sizeY{},sizeZ{};
    bool custom{};
};
struct MenuModel {
    BlockIconLookup blockIcons;
    std::function<BlockIconView(std::string_view,int)> nativeMaterialIcons;
    MenuPage page{MenuPage::Projection};
    input::MenuRoute directMenuRoute{input::MenuRoute::None};
    bool directMenuRoutesReady{true};
    char* pathBuffer{};
    std::size_t pathBufferSize{};
    bool blockOpeningInput{};
    std::string status;
    bool hasLoadedStructure{};
    bool hasSavedProjection{};
    int savedAnchorX{};
    int savedAnchorY{};
    int savedAnchorZ{};
    float uiScale{1.0f};
    // Runtime i18n::Language index; the model never persists this value.
    int language{};

    CaptureDraftModel capture;
    std::uint64_t     captureRevision{};
    bool              captureWorldAvailable{};
    std::string       captureStatus;

    bool structureBoundsEnabled{};
    bool regionBoundsEnabled{};
    bool correctionSeeThrough{};
    bool missingSeeThrough{};
    bool easyPlaceEnabled{};      // ordinary Easy Place
    bool easyPlaceMultiEnabled{}; // explicit high-speed variant
    bool manualPlace{};
    bool rangeEnabled{};
    // Desired route is on but the executor hooks are unavailable.
    bool placementRuntimeReady{true};
    std::uint64_t placementModesRevision{};
    bool experimentalConsent{};
    bool clientOnlyGrabEnabled{};
    input::RadialLayout radialActions = input::defaultRadial;
    int clientOnlyGrabModifiers{2};
    std::vector<std::string> manualPlacementAllowedItems;
    int placementRadius{4};
    int easyPlaceColumnDepth{4};
    int fastRestriction{};
    bool fastRetain{};
    int protectedSlots{};
    bool restoreHand{}, failureHud{true}, autoLayer{};
    int easyPlaceMaxPerTick{4};
    bool legacyFastPlacement{};
    int autoPlacementBreakCooldownSeconds{10};
    // Easy Place counters (EP-02). A non-destructive copy of the in-process
    // telemetry, so the user can see the real dispatch/acceptance numbers
    // instead of only the periodic log line. Never reset by reading them.
    bool easyPlaceStatsAvailable{};
    std::uint64_t easyPlaceTicks{}, easyPlaceSent{}, easyPlaceNativeTrue{},
        easyPlaceNativeFalse{}, easyPlaceRejected{}, easyPlaceNoMaterial{},
        easyPlaceNoTarget{}, easyPlacePlanRejected{}, easyPlaceSuppressed{},
        easyPlaceStairDrift{}, easyPlaceSwapBlocked{};
    std::uint64_t easyPlaceTickAvgUs{}, easyPlaceTickMaxUs{},
        easyPlaceRayAvgUs{}, easyPlaceRayMaxUs{},
        easyPlacePlanAvgUs{}, easyPlacePlanMaxUs{};
    int offsetX{};
    int offsetY{};
    int offsetZ{};
    int rotation{};
    int mirror{};

    float opacity{1.0f};
    float correctionFillOpacity{0.15f};
    float correctionOutlineOpacity{1.0f};
    float comparisonStrength{1.0f};
    float correctionOutlineWidth{1.0f};
    int layerAxis{};
    int layerDisplayMode{};
    int displayLayer{};
    int maxLayerY{};
    int maxLayerX{};
    int sizeX{}, sizeY{}, sizeZ{};
    int materialCount{};

    // Projection-offset wheel gesture. The wheel itself is fixed; the required
    // modifier chord is user-configurable on the Projection page, with the
    // Hotkeys page keeping only an overview entry.
    bool projectionOffsetWheelEnabled{true};
    int  projectionOffsetModifiers{2};
    std::array<HotkeyRow, input::kHotkeyCount> hotkeys{};
    bool hudEnabled{true};
    int hudPosition{1};
    bool hudShowFileName{true};
    bool hudShowLayer{true};
    bool hudShowOverallProgress{false};
    bool hudShowProgress{true};
    bool hudShowWrongState{true};
    bool hudShowWrongType{true};
    bool hudShowExtraBlocks{true};
    bool hudShowProjectedBlockName{true};

    std::vector<MaterialRow> materials; // Legacy popup/test adapter; production acquires an immutable view.
    std::shared_ptr<structure::detail::MaterialListSnapshot const> materialList;
    std::shared_ptr<structure::detail::MaterialListSnapshot const> materialWholeList,materialVisibleList;
    bool materialHudWhole{};
    std::shared_ptr<MaterialsViewState> materialsView;
    io::MaterialExportResult materialExport;
    bool materialPopupRequested{};
    bool materialHudEnabled{};
    int  materialHudPosition{3};
    bool closeRequested{};
    structure::schematic::Snapshot schematic;
    std::vector<RegionRow> regionRows;
    bool regionSupportsCustom{};
    // Projection editing (LH-03/04/05). The values below are a per-frame copy
    // of the controller-owned draft: the menu model is rebuilt every frame, so
    // the typed XYZ/block id must live outside it or it would reset between
    // keystrokes. The controller copies them back after rendering.
    int editX{}, editY{}, editZ{};
    std::string editBlockName{kDefaultProjectionEditBlock};
    std::string editReplaceFrom;
    std::size_t editCount{};
    bool editCanUndo{}, editCanRedo{};
    std::string editUndoLabel, editRedoLabel;
    // Save (LH-05). Enabled only when a structure is loaded and no overlay edit
    // is still pending, so the button can never silently drop user work. The
    // result is reported through the session status (model.status), which is
    // stored as a key so it follows a language switch.
    bool editCanSave{};
    std::shared_ptr<VerifierViewState> verifierView;

    // LHolo Integrated Sync (shared tab). Kept as plain data so the menu pages
    // stay independent of the sync client / network layer.
    int schematicsTab{};                 // 0 = local, 1 = shared
    bool syncAvailable{};
    int syncRole{};                      // sync::Role as int
    std::string syncServerVersion;
    std::vector<sync::SharedPlacementDto> sharedItems;

    // Shared-placement edit (section 4.5). The draft lives in sharedEditView
    // (owned by the controller) so it survives the per-frame model rebuild; the
    // phase and message mirror the sync client so the page can gate and explain.
    std::shared_ptr<SharedEditViewState> sharedEditView;
    std::shared_ptr<SharedMutationGuard> sharedMutationGuard;
    int syncEditPhase{};                  // sync::EditPhase as int
    std::string syncEditPlacementId;      // edited placement, canonical string
    std::string syncEditMessage;
};

struct MenuActions {
    std::function<std::optional<std::string>(std::string_view)> browseStructure;
    std::function<void(std::string_view)> loadStructure, loadStructureAtSourceOrigin;
    std::function<void()> restoreProjection;
    std::function<void()> closeProjection;
    std::function<void()> requestMaterials;
    std::function<void(bool)> setMaterialHudWhole;
    std::function<void(structure::detail::MaterialListScope,std::string const&,bool)> ignoreMaterial;
    std::function<void(structure::detail::MaterialListScope)> clearIgnoredMaterials;
    std::function<void(io::MaterialExportRequest)> exportMaterials;
    std::function<void(HotkeyId)> beginHotkeyCapture;
    std::function<void(HotkeyId)> clearHotkey;
    std::function<void(HotkeyId)> resetHotkey;
    std::function<void()> resetHotkeys;
    std::function<void()> resetCorrectionStyle;
    std::function<void()> giveExperimentalConsent;
    std::function<void(CapturePointId)> usePlayerCapturePosition;
    std::function<void()> clearCapture;
    std::function<void(CaptureDraftModel const&)> exportCapture;
    std::function<void()> refreshSchematics, importSavedSchematic, verifySchematic, cancelVerification, resetVerification;
    std::function<void(std::string const&)> placeSchematic;
    std::function<void(std::uint64_t)> selectPlacement, deletePlacement, movePlacementToFeet, movePlacementToSourceOrigin;
    std::function<void(std::uint64_t,std::string const&)> selectRegion;
    std::function<void(structure::SavedPlacement const&,std::uint64_t)> editPlacement;
    std::function<void(structure::MistakeFilter)> cycleMistake;
    std::function<void(structure::MistakeFilter)> setMistakeFilter;
    std::function<void(structure::schematic::ReportStamp const&, std::size_t)> selectMistake;
    std::function<void()> clearMistakeTarget;
    std::function<void()> refreshShared;
    std::function<void(sync::Uuid const&)> loadShared, downloadShared, editShared, deleteShared;
    // Apply or abandon the draft for the shared placement being edited.
    std::function<void(sync::Uuid const&)> commitSharedEdit, cancelSharedEdit;
    std::function<void()> shareLocalPlacement;
    // Projection editing (LH-03/04/05). Every action runs on the game tick
    // thread through structure::edit; the UI never touches a native block.
    std::function<void(structure::Cell,std::string const&)> editSetCell;
    std::function<void(structure::Cell)> editEraseCell;
    std::function<void(structure::Cell,structure::Cell,std::string const&)> editFillBox;
    std::function<void(std::string const&,std::string const&)> editReplaceAll;
    std::function<void(std::vector<structure::Cell> const&,std::string const&)> editApplySelection;
    std::function<void()> editUndo, editRedo, editCommit, editDiscard;
    // Writes the applied projection to a user-chosen .mcstructure file.
    std::function<void()> editSave;
};

void renderMenu(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics);

} // namespace lholo::ui
