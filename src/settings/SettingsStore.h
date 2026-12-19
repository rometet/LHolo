// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Settings persistence schema. The store only maps the JSON file to/from a
// plain Settings value; applying values to runtime state stays in the caller.

#pragma once

#include "input/HotkeyTypes.h"
#include "ui/HudLayout.h"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace lholo::settings {

inline constexpr int kSettingsSchemaVersion = 14;
enum class SettingsLoadStatus {
    Missing,
    Loaded,
    Invalid,
    UnsupportedVersion,
    Unreadable,
};
// Per-path persistence guard. A failed existing-file load must not be
// overwritten by shutdown or an unrelated menu save. Recovery is explicit.
SettingsLoadStatus settingsLoadStatus() noexcept;
void approveSettingsRecoveryAfterLoadFailure() noexcept;
void approveSettingsRecoveryAfterLoadFailure(std::filesystem::path const& path) noexcept;

struct Settings {
    std::string lastStructurePath;
    // Interface language locale code, for example "ja_JP" or "en_US".
    // Runtime language indices are never persisted.
    std::string language{"ja_JP"};
    float uiScale{2.0f};
    float opacity{1.0f};
    float correctionFillOpacity{0.15f};
    float correctionOutlineOpacity{1.0f};
    float comparisonStrength{1.0f};
    float correctionOutlineWidth{1.0f};
    bool structureBoundsEnabled{true};
    bool regionBoundsEnabled{true};
    bool correctionSeeThrough{false};
    bool missingSeeThrough{false};
    bool experimentalConsent{false};
    // Experimental no-GUI server-authoritative schematic material grabbing.
    // Explicit user opt-in through the Experimental tab, no marker required.
    bool clientOnlyGrabEnabled{false};
    int clientOnlyGrabModifiers{2}; // Ctrl=1, Alt=2, Shift=4; right-click fixed
    // Transient migration metadata: older versions used a marker file.
    bool clientOnlyGrabConfigured{false};
    bool materialHudEnabled{false};
    int materialHudPosition{3};
    // Per-client preference; modes remain session-only. Empty means no exceptions.
    std::vector<std::string> manualPlacementAllowedItems;
    int placementRadius{4};
    // Only consulted while PlacementMode::EasyMulti is explicitly selected.
    // Ordinary Easy Place always places one aim target per tick and never
    // scans a floor band or a hidden column, regardless of these values.
    int easyPlaceColumnDepth{4}; // 1 disables hidden-column expansion in multi
    int fastRestriction{};
    bool fastRetain{};
    int easyPlaceMaxPerTick{4};  // 2-4 native burst cap; 1 = single send
    int autoPlacementBreakCooldownSeconds{10};
    bool hudEnabled{true};
    bool hudShowFileName{true};
    bool hudShowLayer{true};
    bool hudShowOverallProgress{false};
    bool hudShowProgress{true};
    bool hudShowWrongState{true};
    bool hudShowWrongType{true};
    bool hudShowExtraBlocks{true};
    bool hudShowProjectedBlockName{true};
    int hudPosition{1};
    std::array<ui::HudLayout,2> hudLayouts{};
    int guiHotkey{0x2D}; // VK_INSERT
    int guiHotkeyModifiers{0};
    int layerIncreaseHotkey{0x26}; // VK_UP
    int layerDecreaseHotkey{0x28}; // VK_DOWN
    int layerIncreaseHotkeyModifiers{2};
    int layerDecreaseHotkeyModifiers{2};
    int loadProjectionHotkey{0};
    int loadProjectionHotkeyModifiers{0};
    int closeProjectionHotkey{0};
    int closeProjectionHotkeyModifiers{0};
    // Session-mode toggle bindings. The mode itself is persisted separately in
    // placementMode; these only describe the keys that change it.
    int toggleManualHotkey{0};
    int toggleManualHotkeyModifiers{0};
    int toggleEasyPlaceHotkey{0};
    int toggleEasyPlaceHotkeyModifiers{0};
    int toggleRangePlaceHotkey{0};
    int toggleRangePlaceHotkeyModifiers{0};
    // Dedicated explicit high-speed variant key. Missing in older files => 0.
    int toggleEasyPlaceMultiHotkey{0};
    int toggleEasyPlaceMultiHotkeyModifiers{0};
    std::array<int, input::kDirectMenuHotkeyCount> directMenuHotkeys{};
    std::array<int, input::kDirectMenuHotkeyCount> directMenuHotkeyModifiers{};
    // Selected assisted-placement route (place::PlacementMode). Persisted as
    // user intent so a restart, reconnect or world change restores it, while
    // the world-local placement queues are always cleared. 0 = off.
    int placementMode{0};
    // Fixed-gesture input, not a rebindable key slot: the wheel moves the
    // projection offset while this exact modifier mask is held. The gesture is
    // an input preference on the Projection page (the Hotkeys page is only an
    // overview), so it can be disabled and the wheel released to the game. The
    // JSON key keeps the historical "altWheelOffsetEnabled" name for backward
    // compatibility.
    bool projectionOffsetWheelEnabled{true};
    // Ctrl=1, Alt=2, Shift=4. Alt is mandatory (the wheel must never be
    // claimed without it), so only 2/3/6/7 are accepted.
    int projectionOffsetModifiers{2};
    // Move slots in HotkeyId order: left, right, forward, backward, up, down.
    // The first four follow the player's facing; the JSON keys below keep the
    // names the slots had when they were world-axis offsets.
    std::array<int, input::kMoveHotkeyCount> moveHotkeys{0x25, 0x27, 0x26, 0x28, 0x26, 0x28};
    std::array<int, input::kMoveHotkeyCount> moveHotkeyModifiers{1, 1, 1, 1, 4, 4};
    bool hasSavedProjection{false};
    int savedAnchorX{};
    int savedAnchorY{};
    int savedAnchorZ{};
    int savedRotation{};
    int savedMirror{};
    int savedOffsetX{};
    int savedOffsetY{};
    int savedOffsetZ{};
    int savedLayerDisplayMode{};
    int savedDisplayLayer{};
    int savedLayerAxis{};
    bool savedVisible{true}, savedCountExtras{true};
    std::string savedStructurePath;
};

// Installs the bundled initial config only on first launch. Never replaces an
// existing user's config.json; returns false if the template is unavailable or
// the destination already exists. Throws on other filesystem errors.
bool installDefaultSettingsIfMissing(std::filesystem::path const& path,
                                     std::filesystem::path const& templatePath);

// Returns false when the file does not exist. Throws on read or parse errors.
// Future schema versions are rejected before any field is applied.
bool loadSettingsFile(std::filesystem::path const& path, Settings& out);

void saveSettingsFile(std::filesystem::path const& path, Settings const& settings);

} // namespace lholo::settings
