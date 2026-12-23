// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// UI-session ownership and synchronization. Callers receive snapshots or use
// concrete operations; atomics, mutexes and mutable containers never escape.

#pragma once
#include "input/RadialMenu.h"
#include <mutex>

#include "i18n/Message.h"
#include "structure/MaterialList.h"
#include "input/HotkeyTypes.h"
#include "input/MenuRoute.h"
#include "input/NativeTextInputState.h"
#include <functional>
#include "ui/HudLayout.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <utility>

namespace lholo::structure::detail {

struct ActionHintSnapshot {
    std::string   text;
    std::uint64_t expiry{};
};

// Current-layer missing requirements plus matching inventory counts, copied
// together so the render thread never observes mismatched vectors.
struct MaterialHudSnapshot {
    std::vector<MaterialRequirement> requirements;
    std::vector<int>                 available;
    bool                             ready{};
    std::uint64_t                    revision{};
    // A failed nested inventory read must not be shown as zero owned items.
    bool                             availabilityComplete{true};
    std::vector<bool> availabilityKnown;
};

struct HudStateSnapshot {
    bool  enabled{true};
    bool  showFileName{true};
    bool  showLayer{true};
    bool  showOverallProgress{};
    bool  showProgress{true};
    bool  showWrongState{true};
    bool  showWrongType{true};
    bool  showExtraBlocks{true};
    bool  showProjectedBlockName{true};
    int   position{1};
    float uiScale{2.0f};

    [[nodiscard]] bool hasVisibleFields() const noexcept {
        return enabled && (showFileName || showLayer || showOverallProgress || showProgress
            || showWrongState || showWrongType || showExtraBlocks || showProjectedBlockName);
    }
};

struct HotkeyBindingSnapshot {
    unsigned int key{};
    unsigned int modifiers{};
    bool         capturing{};
};

struct PendingHotkeyActions {
    int  offsetX{};
    int  offsetY{};
    int  offsetZ{};
    int  layerDelta{};
    bool settingsSave{};
    bool loadProjection{};
    bool closeProjection{};
    bool toggleManualPlacement{};
    bool toggleEasyPlace{};
    bool toggleRangePlace{};
    bool toggleEasyPlaceMulti{};
};

class StructureUiState {
public:
    static StructureUiState& getInstance();

    input::RadialLayout radialLayout() const {
        std::lock_guard lock(mRadialMutex);
        return mRadialLayout;
    }
    bool setRadialLayout(input::RadialLayout const& layout) {
        std::lock_guard lock(mRadialMutex);
        if (layout == mRadialLayout) return false;
        mRadialLayout = layout;
        return true;
    }

    StructureUiState(StructureUiState const&)            = delete;
    StructureUiState(StructureUiState&&)                 = delete;
    StructureUiState& operator=(StructureUiState const&) = delete;
    StructureUiState& operator=(StructureUiState&&)      = delete;

    [[nodiscard]] bool guiVisible() const;
    [[nodiscard]] bool toggleGuiVisible();
    void setGuiVisible(bool visible);
    [[nodiscard]] bool openingInputBlocked() const;
    void setOpeningInputBlockFrames(int frames);
    void consumeOpeningInputBlockFrame();
    [[nodiscard]] std::uint64_t blockGameInputUntil() const;
    void setBlockGameInputUntil(std::uint64_t deadline);

    [[nodiscard]] HudStateSnapshot hud() const;
    [[nodiscard]] ui::HudLayout hudLayout(unsigned id) const;
    bool setHudLayout(unsigned id,ui::HudLayout const&);
    bool setUiScale(float scale);
    bool applyHud(HudStateSnapshot const& snapshot);

    [[nodiscard]] HotkeyBindingSnapshot hotkey(std::size_t index) const;
    [[nodiscard]] HotkeyBindingSnapshot inputHotkey(std::size_t index) const;
    void setHotkey(std::size_t index, unsigned int key, unsigned int modifiers);
    [[nodiscard]] std::optional<std::size_t> capturingHotkey() const;
    void beginHotkeyCapture(std::size_t index);
    void stopHotkeyCapture();
    void clearHotkey(std::size_t index);
    void bindCapturedHotkey(
        std::size_t  index,
        unsigned int key,
        unsigned int modifiers
    );
    void resetHotkey(std::size_t index);
    void resetHotkeys();
    [[nodiscard]] std::optional<std::size_t> firstHotkeyConflict(std::size_t index) const;
    [[nodiscard]] std::uint64_t menuRouteGeneration() const;
    bool queueMenuRoute(input::MenuRouteIntent intent);
    [[nodiscard]] std::optional<input::MenuRouteIntent> consumeMenuRoute();
    [[nodiscard]] bool hasPendingMenuRoute() const;
    void cancelMenuRoutes();
    bool applyMenuRouteIfCurrent(input::MenuRouteIntent const& intent,bool currentInteractionBlocked,std::function<void()> const& apply);
    void discardMenuRoute(input::MenuRouteIntent const& intent);
    void setUiInteractionBlocked(bool blocked);
    [[nodiscard]] bool uiInteractionBlocked() const;
    void setNativeTextInputFlag(input::NativeTextInputFlag flag, bool blocked);
    [[nodiscard]] std::uint64_t nativeTextInputToken(input::NativeTextInputFlag flag) const;
    void clearNativeTextInputFlagIfCurrent(input::NativeTextInputFlag flag,std::uint64_t token);
    void setNativeTextInputHooksReady(bool ready);
    [[nodiscard]] bool nativeTextInputBlocked() const;
    [[nodiscard]] bool nativeTextInputHooksReady() const;
    void releaseHotkey(std::size_t index);

    void setControlHeld(bool held);
    void setAltHeld(bool held);
    void setShiftHeld(bool held);
    [[nodiscard]] unsigned int currentHotkeyModifiers() const;
    // Raw modifier tracking (event-driven keydown/keyup), not tied to any
    // rebindable hotkey slot. Drives the wheel projection offset.
    // Preferences for that fixed gesture: the key handler, the wheel handler
    // and the hotbar lock all consult the same predicate, so disabling or
    // rebinding it releases the old wheel claim immediately instead of
    // leaving a half-claimed modifier or a stuck hotbar lock.
    [[nodiscard]] bool projectionOffsetWheelEnabled() const;
    bool setProjectionOffsetWheelEnabled(bool enabled);
    [[nodiscard]] unsigned int projectionOffsetModifiers() const;
    // Ctrl=1, Alt=2, Shift=4. Alt is mandatory so the gesture cannot steal
    // the wheel from sprint (Ctrl) or sneak (Shift) scrolling.
    bool setProjectionOffsetModifiers(unsigned int modifiers);
    // True only while the gesture is enabled, a projection exists conceptually,
    // and exactly the configured modifier mask is held. Callers still check the
    // loaded projection/GUI state they own.
    [[nodiscard]] bool projectionOffsetModifiersHeld() const;
    [[nodiscard]] bool tryPressHotkey(std::size_t index);
    [[nodiscard]] bool releaseHotkeysForKey(unsigned int key, std::uint64_t now);
    void resetHotkeyState();
    [[nodiscard]] std::uint64_t ignoreHotkeyUntil() const;
    void setIgnoreHotkeyUntil(std::uint64_t deadline);

    // Accumulates a world-space step. The direction of a move hotkey depends on
    // the player's facing, so it is resolved by the caller in input/ViewMoveBasis
    // and only the resulting delta reaches this state.
    void queueOffsetDelta(int deltaX, int deltaY, int deltaZ);
    void queueLayerDelta(int delta);
    void queueLoadProjection();
    void queueCloseProjection();
    void queueToggleManualPlacement();
    void queueToggleEasyPlace();
    void queueToggleRangePlace();
    void queueToggleEasyPlaceMulti();
    void requestSettingsSave();
    [[nodiscard]] PendingHotkeyActions consumePendingHotkeyActions();

    [[nodiscard]] bool experimentalConsentGiven() const;
    void setExperimentalConsentGiven(bool given);
    [[nodiscard]] bool materialHudEnabled() const;
    void setMaterialHudEnabled(bool enabled);
    [[nodiscard]] int materialHudPosition() const;
    void setMaterialHudPosition(int position);
    // Hints are stored as key plus arguments so a pending hint follows a
    // language switch like every other interface string.
    void setActionHint(i18n::Message message, std::uint64_t expiry);
    [[nodiscard]] std::uint64_t actionHintExpiry() const;
    [[nodiscard]] ActionHintSnapshot actionHint() const;

    void requestMaterialList();
    void requestMaterialAvailabilityRefresh() { mMaterialAvailabilityRequested.store(true,std::memory_order_release); }
    bool consumeMaterialAvailabilityRefresh() { return mMaterialAvailabilityRequested.exchange(false,std::memory_order_acq_rel); }
    [[nodiscard]] bool consumeMaterialListRequest();
    [[nodiscard]] bool materialListReady() const;
    void replaceMaterialRequirements(std::vector<MaterialRequirement> materials);
    [[nodiscard]] std::vector<MaterialRequirement> materialRequirements() const;
    [[nodiscard]] std::uint64_t materialListToken() const;
    [[nodiscard]] std::shared_ptr<MaterialListSnapshot const> materialListView() const;
    [[nodiscard]] std::shared_ptr<MaterialListSnapshot const> visibleMaterialListView() const;
    [[nodiscard]] std::pair<std::shared_ptr<MaterialListSnapshot const>,std::shared_ptr<MaterialListSnapshot const>> materialLedgerViews() const;
    bool publishMaterialLedger(MaterialListSnapshot whole, MaterialListSnapshot visible,
        std::uint64_t expectedToken, std::uint64_t expectedHudRevision, bool ready, bool inventoryComplete);
    bool materialHudWhole() const { return mMaterialHudWhole.load(std::memory_order_acquire); }
    void setMaterialHudWhole(bool value);
    void retireMaterialLedgerProgress();
    bool publishMaterialList(std::vector<MaterialRequirement> materials, std::vector<std::optional<int>> available,
        std::uint64_t generation, std::string source, std::uint64_t expectedToken);
    bool setMaterialListAvailability(MaterialListScope scope, std::vector<std::optional<int>> counts);
    bool setMaterialIgnored(MaterialListScope scope, std::string const& key, bool ignored);
    bool clearMaterialIgnored(MaterialListScope scope);
    // The material-list popup and the current-layer HUD deliberately own
    // separate snapshots: the popup covers the whole structure, while the HUD
    // follows projection correction and layer visibility.
    // Capture before validating a result's projection key. A clear or newer
    // requirements publication invalidates the later conditional commit.
    [[nodiscard]] std::uint64_t materialHudRevision() const;
    bool replaceMaterialHudSnapshot(
        std::vector<MaterialRequirement> materials,
        std::vector<int>                 available,
        std::optional<std::uint64_t>     expectedRevision = std::nullopt,
        bool                             availabilityComplete = true
    );
    bool setMaterialHudAvailability(std::uint64_t revision, std::vector<int> counts, bool complete = true);
    [[nodiscard]] MaterialHudSnapshot materialHudSnapshot() const;
    // A Present frame keeps this immutable owner alive until all borrowed
    // display-name pointers have been drawn. Publication and acquisition are
    // constant-time under the material mutex; no per-frame string copies.
    [[nodiscard]] std::shared_ptr<MaterialHudSnapshot const> materialHudView() const;
    void clearMaterialHud();
    void clearMaterials();

    // Clears transient UI and queued actions owned by the current world. User
    // preferences (HUD layout, hotkey bindings, consent) remain unchanged.
    void resetWorldSession();

private:
    mutable std::mutex mRadialMutex;
    input::RadialLayout mRadialLayout = input::defaultRadial;
    StructureUiState();

    struct HotkeyStorage {
        std::atomic_uint key{};
        std::atomic_uint modifiers{};
        std::atomic_bool capturing{};
        std::atomic_bool held{};
    };

    [[nodiscard]] HotkeyStorage* hotkeyStorage(std::size_t index);
    [[nodiscard]] HotkeyStorage const* hotkeyStorage(std::size_t index) const;

    std::atomic_bool     mGuiVisible{false};
    std::atomic_int      mOpeningInputBlockFrames{0};
    std::atomic_uint64_t mBlockGameInputUntil{};
    mutable std::mutex mMenuRouteMutex;
    std::optional<input::MenuRouteIntent> mPendingMenuRoute;
    std::atomic_uint64_t mMenuRouteGeneration{};
    bool mMenuRouteOpeningGui{};
    void cancelMenuRoutesLocked();
    std::atomic_bool mUiInteractionBlocked{};
    input::NativeTextInputState mNativeTextInput;
    std::atomic_bool mNativeTextInputHooksReady{};

    mutable std::mutex mHudLayoutMutex;
    std::array<ui::HudLayout,2> mHudLayouts{};
    std::atomic_bool  mHudEnabled{true};
    std::atomic_bool  mHudShowFileName{true};
    std::atomic_bool  mHudShowLayer{true};
    std::atomic_bool  mHudShowOverallProgress{false};
    std::atomic_bool  mHudShowProgress{true};
    std::atomic_bool  mHudShowWrongState{true};
    std::atomic_bool  mHudShowWrongType{true};
    std::atomic_bool  mHudShowExtraBlocks{true};
    std::atomic_bool  mHudShowProjectedBlockName{true};
    std::atomic_int   mHudPosition{1};
    std::atomic<float> mUiScale{2.0f};

    std::array<HotkeyStorage, input::kHotkeyCount> mHotkeys;
    std::atomic_bool mControlHeld{false};
    std::atomic_bool mAltHeld{false};
    std::atomic_bool mShiftHeld{false};
    std::atomic_bool mProjectionOffsetWheelEnabled{true};
    std::atomic_uint mProjectionOffsetModifiers{2};
    std::array<std::atomic_uint64_t, 256> mConsumeKeyReleaseUntil{};

    std::atomic_int      mPendingOffsetX{0};
    std::atomic_int      mPendingOffsetY{0};
    std::atomic_int      mPendingOffsetZ{0};
    std::atomic_int      mPendingLayerDelta{0};
    std::atomic_bool     mPendingLoadProjection{false};
    std::atomic_bool     mPendingCloseProjection{false};
    std::atomic_bool     mPendingToggleManualPlacement{false};
    std::atomic_bool     mPendingToggleEasyPlace{false};
    std::atomic_bool     mPendingToggleRangePlace{false};
    std::atomic_bool     mPendingToggleEasyPlaceMulti{false};
    std::atomic_bool     mPendingSettingsSave{false};
    std::atomic_uint64_t mIgnoreHotkeyUntil{0};

    std::atomic_bool mExperimentalConsent{false};
    std::atomic_bool mMaterialHudEnabled{false};
    std::atomic_int  mMaterialHudPosition{3};
    mutable std::mutex mActionHintMutex;
    i18n::Message      mActionHintMessage;
    std::atomic_uint64_t mActionHintExpiry{};

    mutable std::mutex                mMaterialMutex;
    std::atomic_bool                  mMaterialListRequested{false};
    std::atomic_bool                  mMaterialListReady{false};
    std::atomic_bool                  mMaterialAvailabilityRequested{false};
    std::shared_ptr<MaterialListSnapshot const> mMaterialList;
    std::shared_ptr<MaterialListSnapshot const> mVisibleMaterialList;
    std::atomic_bool mMaterialHudWhole{false};
    std::uint64_t mMaterialListToken{}, mMaterialListRevision{};
    std::shared_ptr<MaterialHudSnapshot const> mMaterialHud;
    std::uint64_t                     mMaterialHudRevision{};
};

} // namespace lholo::structure::detail
