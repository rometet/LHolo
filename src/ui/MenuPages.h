// LHolo - Fluent-style menu pages

#pragma once

#include <array>
#include <string>

#include "ui/LHoloMenu.h"

namespace lholo::ui {

// Displayed title plus a stable ###ID, so the popup keeps one Dear ImGui
// identity while the title follows the selected language.
std::string materialPopupName();
char const* pageName(MenuPage page);

void renderNavigation(MenuModel& model, UiMetrics const& metrics, bool compact = false);

// Read-only shortcut reminder for a feature page (label plus the binding that
// is edited on the Hotkeys page). It cannot assign, clear or reset a key.
void renderHotkeySummary(MenuModel const& model, HotkeyId id);

// Modifier chords offered for the wheel gesture. Alt is mandatory, so only
// chords containing Alt appear; the masks match projectionOffsetModifiers.
inline constexpr std::array<unsigned int, 5> kWheelGestureMasks{2, 3, 6, 7, 0};

// Right-click gesture modifier chords. The right mouse button is fixed, so only
// the modifier mask is selectable; the values match clientOnlyGrabModifiers.
inline constexpr std::array<int, 8> kGrabGestureMasks{1, 2, 3, 4, 5, 6, 7, 0};

// Combo list labels for the same chords, parallel to kGrabGestureMasks.
inline constexpr std::array<char const*, 8> kGrabGestureLabels{
    "Ctrl + Right Click", "Alt + Right Click", "Ctrl + Alt + Right Click",
    "Shift + Right Click", "Ctrl + Shift + Right Click",
    "Alt + Shift + Right Click", "Ctrl + Alt + Shift + Right Click", ""};

// Index of `modifiers` in kGrabGestureMasks, or Alt (the persisted default) when
// the stored value is outside the supported range.
int grabGestureIndex(int modifiers);

// Human-readable name of the whole gesture, for read-only feature-page text.
std::string wheelGestureDisplay(MenuModel const& model);
std::string grabGestureDisplay(int modifiers);

// The only place a key can be assigned, reset or cleared: one row per
// HotkeyId slot plus the wheel and right-click modifier gestures. Feature pages
// show the binding read-only and never hold a second editor.
void renderHotkeysPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics);

void renderProjectionPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics);
void renderSchematicsPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics);
// Projection editing controls (LH-03/04/05). Rendered inside the Schematics
// page; exposed separately so the UI tests can drive it in isolation.
void renderProjectionEditSection(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics);

// Which projection-edit controls are usable this frame. Pure so the gating can
// be tested without ImGui: a control is enabled only when its action exists AND
// the model state makes the operation meaningful.
struct ProjectionEditControlState {
    bool set{}, erase{}, fill{}, replace{}, undo{}, redo{}, commit{}, discard{}, save{};
};
[[nodiscard]] ProjectionEditControlState projectionEditControls(
    MenuModel const& model, MenuActions const& actions
);
// False means an action changed the snapshot: do not render its old body this frame.
bool renderVerificationToolbar(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics);
void renderVerificationPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics, bool includeToolbar = true);
void renderMaterialsPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics);
void renderSelectedMaterials(MenuModel const& model);
void renderCreateStructurePage(
    MenuModel& model, MenuActions const& actions, UiMetrics const& metrics
);
void renderPlacementModeSelector(MenuModel& model, UiMetrics const& metrics);
void renderExperimentalPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics, bool includeMode = true);
void renderTransformPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics,
    bool includeHotkeys = true);
void renderRenderPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics);
void renderHudPage(MenuModel& model, UiMetrics const& metrics);
void renderInterfacePage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics);
void renderMaterialPopup(MenuModel const& model, UiMetrics const& metrics);

} // namespace lholo::ui
