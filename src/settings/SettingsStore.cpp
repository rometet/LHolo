// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "settings/SettingsStore.h"
#include "input/MenuRoute.h"
#include "projection/core/ComparisonStyle.h"
#include "place/ManualPlacementRules.h"
#include "place/PlacementModes.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <atomic>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <system_error>
#include <utility>

#include <Windows.h>

#include <nlohmann/json.hpp>

namespace lholo::settings {
namespace {

float comparisonNumber(nlohmann::json const& json, char const* key, float fallback) {
    auto const value = json.find(key);
    // A malformed new preference does not discard the remaining settings.
    return value != json.end() && value->is_number() ? value->get<float>() : fallback;
}

template <class T>
T valueWithLegacyKey(nlohmann::json const& json, char const* currentKey, char const* legacyKey, T fallback) {
    // Parse only the selected field. json.value(current, json.value(legacy,
    // fallback)) eagerly validates obsolete data even when current is present.
    if (auto const current = json.find(currentKey); current != json.end()) {
        return current->get<T>();
    }
    return json.value(legacyKey, fallback);
}

int normalizeProjectionOffsetModifiers(int value) {
    // Alt (bit 2) is mandatory: Ctrl-only/Shift-only would claim the wheel
    // while sprinting/sneaking. Invalid masks fall back to the Alt default.
    if (value == 0) return 0; // Explicitly disabled gesture.
    value = std::clamp(value, 1, 7);
    return (value & 2) != 0 ? value : 2;
}

[[noreturn]] void throwFileError(char const* operation, DWORD error) {
    throw std::system_error(static_cast<int>(error), std::system_category(), operation);
}

void writeAtomically(std::filesystem::path const& path, std::string const& contents) {
    static std::atomic_uint64_t sequence{};
    struct TemporaryFile {
        std::filesystem::path path;
        HANDLE handle{INVALID_HANDLE_VALUE};
        bool owned{};
        ~TemporaryFile() {
            if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
            if (owned) DeleteFileW(path.c_str());
        }
    } temporary;
    for (int attempt = 0; attempt < 64; ++attempt) {
        temporary.path = path.native() + L".lholo-tmp-" + std::to_wstring(GetCurrentProcessId())
            + L"-" + std::to_wstring(sequence.fetch_add(1, std::memory_order_relaxed));
        temporary.handle = CreateFileW(temporary.path.c_str(), GENERIC_WRITE, 0,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (temporary.handle != INVALID_HANDLE_VALUE) { temporary.owned = true; break; }
        auto const error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) {
            throwFileError("create settings temporary file", error);
        }
    }
    if (!temporary.owned) throwFileError("allocate settings temporary filename", ERROR_FILE_EXISTS);
    std::size_t offset{};
    while (offset < contents.size()) {
        auto const amount = static_cast<DWORD>((std::min)(contents.size() - offset,
            static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())));
        DWORD written{};
        if (!WriteFile(temporary.handle, contents.data() + offset, amount, &written, nullptr)) {
            throwFileError("write settings", GetLastError());
        }
        if (!written) throwFileError("write settings", ERROR_WRITE_FAULT);
        offset += written;
    }
    if (!FlushFileBuffers(temporary.handle)) throwFileError("flush settings", GetLastError());
    auto const handle = std::exchange(temporary.handle, INVALID_HANDLE_VALUE);
    if (!CloseHandle(handle)) throwFileError("close settings", GetLastError());
    if (!MoveFileExW(temporary.path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throwFileError("replace settings", GetLastError());
    }
    temporary.owned = false;
}

std::atomic<SettingsLoadStatus> g_settingsLoadStatus{SettingsLoadStatus::Missing};
std::mutex g_settingsStateMutex;
std::map<std::filesystem::path, SettingsLoadStatus> g_settingsLoadFailures;
std::set<std::filesystem::path> g_settingsRecoveryApproved;
std::filesystem::path g_lastSettingsPath;

std::filesystem::path normalizedSettingsPath(std::filesystem::path const& path) noexcept {
    std::error_code error;
    auto absolute = std::filesystem::absolute(path, error);
    return (error ? path : absolute).lexically_normal();
}

void noteSettingsLoadStarted(std::filesystem::path const& path) {
    auto const normalized = normalizedSettingsPath(path);
    std::lock_guard lock(g_settingsStateMutex);
    g_lastSettingsPath = normalized;
    g_settingsRecoveryApproved.erase(normalized);
}

void noteSettingsLoadFinished(std::filesystem::path const& path, SettingsLoadStatus status) {
    auto const normalized = normalizedSettingsPath(path);
    std::lock_guard lock(g_settingsStateMutex);
    g_lastSettingsPath = normalized;
    if (status == SettingsLoadStatus::Invalid
        || status == SettingsLoadStatus::UnsupportedVersion
        || status == SettingsLoadStatus::Unreadable) {
        g_settingsLoadFailures[normalized] = status;
    } else {
        g_settingsLoadFailures.erase(normalized);
        g_settingsRecoveryApproved.erase(normalized);
    }
    g_settingsLoadStatus.store(status, std::memory_order_release);
}

bool settingsSaveBlocked(std::filesystem::path const& path) {
    auto const normalized = normalizedSettingsPath(path);
    std::lock_guard lock(g_settingsStateMutex);
    return g_settingsLoadFailures.contains(normalized)
        && !g_settingsRecoveryApproved.contains(normalized);
}

} // namespace

SettingsLoadStatus settingsLoadStatus() noexcept {
    return g_settingsLoadStatus.load(std::memory_order_acquire);
}

void approveSettingsRecoveryAfterLoadFailure(std::filesystem::path const& path) noexcept {
    auto const normalized = normalizedSettingsPath(path);
    std::lock_guard lock(g_settingsStateMutex);
    if (g_settingsLoadFailures.contains(normalized))
        g_settingsRecoveryApproved.insert(normalized);
}

void approveSettingsRecoveryAfterLoadFailure() noexcept {
    std::filesystem::path path;
    {
        std::lock_guard lock(g_settingsStateMutex);
        path = g_lastSettingsPath;
    }
    if (!path.empty()) approveSettingsRecoveryAfterLoadFailure(path);
}

bool installDefaultSettingsIfMissing(
    std::filesystem::path const& path,
    std::filesystem::path const& templatePath
) {
    // The original user's config always wins, including on upgrades.
    // copy_options::none explicitly rejects an existing destination even if
    // another actor creates it after our existence check.
    if (std::filesystem::exists(path) || !std::filesystem::is_regular_file(templatePath)) {
        return false;
    }
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
    std::error_code error;
    bool const copied = std::filesystem::copy_file(
        templatePath, path, std::filesystem::copy_options::none, error);
    if (error && error != std::errc::file_exists) {
        throw std::filesystem::filesystem_error(
            "install default LHolo settings", templatePath, path, error);
    }
    return copied;
}

bool loadSettingsFile(std::filesystem::path const& path, Settings& out) {
    enum class Phase { Reading, Parsing, ApplyingFields, UnsupportedVersion };
    Phase phase = Phase::Reading;
    noteSettingsLoadStarted(path);
    try {
    if (!std::filesystem::exists(path)) {
        noteSettingsLoadFinished(path, SettingsLoadStatus::Missing);
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("无法打开配置文件");
    phase = Phase::Parsing;
    auto const json = nlohmann::json::parse(input, nullptr, true, true);
    auto const schemaVersion = json.value("version", 0);
    if (schemaVersion > kSettingsSchemaVersion) {
        phase = Phase::UnsupportedVersion;
        throw std::runtime_error("配置文件的 schema 版本高于当前 LHolo");
    }

    phase = Phase::ApplyingFields;
    auto parsed = out;
    parsed.lastStructurePath = json.value("lastStructurePath", parsed.lastStructurePath);
    if (auto const language = json.find("language");
        language != json.end() && language->is_string()) {
        parsed.language = language->get<std::string>();
    } else {
        // Language preferences intentionally have no old integer migration:
        // missing or malformed values use the default locale.
        parsed.language = "ja_JP";
    }
    parsed.uiScale = json.value("uiScale", parsed.uiScale);
    parsed.opacity = json.value("opacity", parsed.opacity);
    parsed.correctionFillOpacity = json.value("correctionFillOpacity", parsed.correctionFillOpacity);
    parsed.correctionOutlineOpacity = json.value("correctionOutlineOpacity", parsed.correctionOutlineOpacity);
    parsed.comparisonStrength = projection::detail::normalizeComparisonStrength(
        comparisonNumber(json, "comparisonStrength", parsed.comparisonStrength));
    parsed.correctionOutlineWidth = projection::detail::normalizeCorrectionOutlineWidth(
        comparisonNumber(json, "correctionOutlineWidth", parsed.correctionOutlineWidth));
    parsed.structureBoundsEnabled = json.value("structureBoundsEnabled", parsed.structureBoundsEnabled);
    parsed.regionBoundsEnabled = json.value("regionBoundsEnabled", parsed.regionBoundsEnabled);
    parsed.correctionSeeThrough = json.value("correctionSeeThrough", parsed.correctionSeeThrough);
    parsed.missingSeeThrough = json.value("missingSeeThrough", parsed.missingSeeThrough);
    parsed.experimentalConsent = json.value("experimentalConsent", parsed.experimentalConsent);
    parsed.clientOnlyGrabEnabled = false;
    parsed.clientOnlyGrabModifiers=2;
    if (auto found=json.find("clientOnlyGrabModifiers");
        found!=json.end() && found->is_number_integer()) {
        const int value=found->get<int>();
        if(value>=0 && value<=7)parsed.clientOnlyGrabModifiers=value;
    }
    parsed.clientOnlyGrabConfigured = false;
    if (auto const value=json.find("clientOnlyGrabEnabled");
        value!=json.end() && value->is_boolean()) {
        parsed.clientOnlyGrabEnabled=value->get<bool>();
        parsed.clientOnlyGrabConfigured=true;
    }
    parsed.materialHudEnabled = json.value("materialHudEnabled", parsed.materialHudEnabled);
    parsed.materialHudPosition = json.value("materialHudPosition", parsed.materialHudPosition);
    // Malformed/missing lists fail closed without invalidating unrelated settings.
    parsed.manualPlacementAllowedItems.clear();
    if (auto const allowed = json.find("manualPlacementAllowedItems");
        allowed != json.end() && allowed->is_array()
        && allowed->size() <= place::detail::kMaxManualPlacementAllowedItems) {
        std::vector<std::string> items;
        bool valid = true;
        for (auto const& value : *allowed) {
            if (!value.is_string()) { valid = false; break; }
            items.push_back(value.get<std::string>());
        }
        if (valid) {
            if (auto normalized = place::detail::normalizeManualPlacementAllowedItems(items)) {
                parsed.manualPlacementAllowedItems = std::move(*normalized);
            }
        }
    }
    parsed.placementRadius = json.value("placementRadius", parsed.placementRadius);
    if (auto it=json.find("fastRestriction"); it!=json.end() && it->is_number_integer())
        parsed.fastRestriction=static_cast<int>(std::clamp(it->get<double>(),0.0,3.0));
    if (auto it=json.find("fastRetain"); it!=json.end() && it->is_boolean())
        parsed.fastRetain=it->get<bool>();
    if (auto const count = json.find("easyPlaceMaxPerTick");
        count != json.end() && count->is_number_integer()) {
        parsed.easyPlaceMaxPerTick = static_cast<int>(
            std::clamp(count->get<double>(), 1.0, 4.0));
    }
    if (auto const depth = json.find("easyPlaceColumnDepth");
        depth != json.end() && depth->is_number_integer()) {
        parsed.easyPlaceColumnDepth = static_cast<int>(
            std::clamp(depth->get<double>(), 1.0, 4.0));
    }
    parsed.autoPlacementBreakCooldownSeconds = json.value(
        "autoPlacementBreakCooldownSeconds",
        parsed.autoPlacementBreakCooldownSeconds
    );
    parsed.hudEnabled = json.value("hudEnabled", parsed.hudEnabled);
    parsed.hudShowFileName = json.value("hudShowFileName", parsed.hudShowFileName);
    parsed.hudShowLayer = json.value("hudShowLayer", parsed.hudShowLayer);
    parsed.hudShowOverallProgress = json.value("hudShowOverallProgress", parsed.hudShowOverallProgress);
    parsed.hudShowProgress = json.value("hudShowProgress", parsed.hudShowProgress);
    parsed.hudShowWrongState = json.value("hudShowWrongState", parsed.hudShowWrongState);
    parsed.hudShowWrongType = json.value("hudShowWrongType", parsed.hudShowWrongType);
    parsed.hudShowExtraBlocks = json.value("hudShowExtraBlocks", parsed.hudShowExtraBlocks);
    parsed.hudShowProjectedBlockName = valueWithLegacyKey(
        json,
        "hudShowProjectedBlockName",
        "hudShowBlockEntity",
        parsed.hudShowProjectedBlockName
    );
    parsed.hudPosition = json.value("hudPosition", parsed.hudPosition);
    if(auto found=json.find("hudLayouts");found!=json.end()&&found->is_array()&&found->size()==2) {
        for(unsigned i=0;i<2;++i)try {auto const& j=(*found)[i];ui::HudLayout v{j.value("custom",false),j.value("x",0.f),j.value("y",0.f),j.value("scale",1.f),j.value("anchor",0)};if(ui::validHudLayout(v))parsed.hudLayouts[i]=v;}catch(...){}
    }
    parsed.guiHotkey = json.value("guiHotkey", parsed.guiHotkey);
    parsed.guiHotkeyModifiers = json.value("guiHotkeyModifiers", parsed.guiHotkeyModifiers);
    // Upstream schema 12 used Simplified Chinese and Alt+M as defaults. On the
    // first launch of this Japanese fork, migrate only those exact defaults;
    // custom languages and key bindings remain untouched. Schema 13 prevents
    // the migration from running again after the user changes a preference.
    if (schemaVersion <= 12) {
        if (parsed.language == "zh_CN") parsed.language = "ja_JP";
        if (parsed.guiHotkey == 'M' && parsed.guiHotkeyModifiers == 2) {
            parsed.guiHotkey = 0x2D; // VK_INSERT
            parsed.guiHotkeyModifiers = 0;
        }
    }
    parsed.layerIncreaseHotkey = json.value("layerIncreaseHotkey", parsed.layerIncreaseHotkey);
    parsed.layerDecreaseHotkey = json.value("layerDecreaseHotkey", parsed.layerDecreaseHotkey);
    parsed.layerIncreaseHotkeyModifiers
        = json.value("layerIncreaseHotkeyModifiers", parsed.layerIncreaseHotkeyModifiers);
    parsed.layerDecreaseHotkeyModifiers
        = json.value("layerDecreaseHotkeyModifiers", parsed.layerDecreaseHotkeyModifiers);
    parsed.loadProjectionHotkey = json.value("loadProjectionHotkey", parsed.loadProjectionHotkey);
    parsed.loadProjectionHotkeyModifiers
        = json.value("loadProjectionHotkeyModifiers", parsed.loadProjectionHotkeyModifiers);
    parsed.closeProjectionHotkey = json.value("closeProjectionHotkey", parsed.closeProjectionHotkey);
    parsed.closeProjectionHotkeyModifiers
        = json.value("closeProjectionHotkeyModifiers", parsed.closeProjectionHotkeyModifiers);
    // Restore the manual-placement toggle field and its Easy/Range siblings.
    // Older upstream schemas already used "toggleEasyHotkey"/"toggleRangeHotkey",
    // so those names are read as fallbacks even though new files use the
    // explicit *Place* names.
    parsed.toggleManualHotkey = json.value("toggleManualHotkey", parsed.toggleManualHotkey);
    parsed.toggleManualHotkeyModifiers
        = json.value("toggleManualHotkeyModifiers", parsed.toggleManualHotkeyModifiers);
    parsed.toggleEasyPlaceHotkey = valueWithLegacyKey(
        json, "toggleEasyPlaceHotkey", "toggleEasyHotkey", parsed.toggleEasyPlaceHotkey);
    parsed.toggleEasyPlaceHotkeyModifiers = valueWithLegacyKey(
        json, "toggleEasyPlaceHotkeyModifiers", "toggleEasyHotkeyModifiers",
        parsed.toggleEasyPlaceHotkeyModifiers);
    parsed.toggleRangePlaceHotkey = valueWithLegacyKey(
        json, "toggleRangePlaceHotkey", "toggleRangeHotkey", parsed.toggleRangePlaceHotkey);
    parsed.toggleRangePlaceHotkeyModifiers = valueWithLegacyKey(
        json, "toggleRangePlaceHotkeyModifiers", "toggleRangeHotkeyModifiers",
        parsed.toggleRangePlaceHotkeyModifiers);
    // Additive field: an older v14 file simply has no binding here, and the
    // default (unassigned) preserves its previous input behavior. Never infer
    // this key or the EasyMulti mode from the legacy burst/depth values.
    parsed.toggleEasyPlaceMultiHotkey = json.value(
        "toggleEasyPlaceMultiHotkey", parsed.toggleEasyPlaceMultiHotkey);
    parsed.toggleEasyPlaceMultiHotkeyModifiers = json.value(
        "toggleEasyPlaceMultiHotkeyModifiers",
        parsed.toggleEasyPlaceMultiHotkeyModifiers);
    if (auto const persistedMode = json.find("placementMode");
        persistedMode != json.end() && persistedMode->is_number_integer()) {
        auto const value = persistedMode->get<int>();
        // A corrupt or future value must not arm an unknown route.
        if (place::isValidPlacementMode(value)) parsed.placementMode = value;
    }
    parsed.projectionOffsetWheelEnabled = json.value(
        "altWheelOffsetEnabled", parsed.projectionOffsetWheelEnabled);
    if (auto const offsetModifiers = json.find("projectionOffsetModifiers");
        offsetModifiers != json.end() && offsetModifiers->is_number_integer()) {
        auto const value = offsetModifiers->get<int>();
        // Alt (2) is mandatory: Ctrl-only/Shift-only would claim the wheel
        // during sprint/sneak. Anything else keeps the previous/default Alt.
        if (value == 0 || (value >= 1 && value <= 7 && (value & 2) != 0)) {
            parsed.projectionOffsetModifiers = value;
        }
    }
    for (std::size_t index=0;index<input::kDirectMenuHotkeyCount;++index) {
        parsed.directMenuHotkeys[index]=json.value(input::kDirectMenuSettingKeys[index],0);
        parsed.directMenuHotkeyModifiers[index]=json.value(input::kDirectMenuModifierKeys[index],0);
    }

    // Slot order: left, right, forward, backward, up, down. These are the
    // directions the slots produce now; configs written while the slots were
    // world-axis offsets carry the old names and are still read as a fallback,
    // so upgrading never resets a binding.
    static char const* moveKeyNames[]{
        "moveLeftHotkey",
        "moveRightHotkey",
        "moveForwardHotkey",
        "moveBackwardHotkey",
        "moveUpHotkey",
        "moveDownHotkey"
    };
    static char const* moveModifierNames[]{
        "moveLeftHotkeyModifiers",
        "moveRightHotkeyModifiers",
        "moveForwardHotkeyModifiers",
        "moveBackwardHotkeyModifiers",
        "moveUpHotkeyModifiers",
        "moveDownHotkeyModifiers"
    };
    static char const* legacyMoveKeyNames[]{
        "moveXMinusHotkey",
        "moveXPlusHotkey",
        "moveZMinusHotkey",
        "moveZPlusHotkey",
        "moveYPlusHotkey",
        "moveYMinusHotkey"
    };
    static char const* legacyMoveModifierNames[]{
        "moveXMinusHotkeyModifiers",
        "moveXPlusHotkeyModifiers",
        "moveZMinusHotkeyModifiers",
        "moveZPlusHotkeyModifiers",
        "moveYPlusHotkeyModifiers",
        "moveYMinusHotkeyModifiers"
    };
    for (std::size_t index = 0; index < parsed.moveHotkeys.size(); ++index) {
        parsed.moveHotkeys[index] = valueWithLegacyKey(
            json,
            moveKeyNames[index],
            legacyMoveKeyNames[index],
            parsed.moveHotkeys[index]
        );
        parsed.moveHotkeyModifiers[index] = valueWithLegacyKey(
            json,
            moveModifierNames[index],
            legacyMoveModifierNames[index],
            parsed.moveHotkeyModifiers[index]
        );
    }

    parsed.hasSavedProjection = json.value("hasSavedProjection", parsed.hasSavedProjection);
    parsed.savedAnchorX = json.value("savedAnchorX", parsed.savedAnchorX);
    parsed.savedAnchorY = json.value("savedAnchorY", parsed.savedAnchorY);
    parsed.savedAnchorZ = json.value("savedAnchorZ", parsed.savedAnchorZ);
    parsed.savedRotation = json.value("savedRotation", parsed.savedRotation);
    parsed.savedMirror = json.value("savedMirror", parsed.savedMirror);
    parsed.savedVisible = json.value("savedVisible", true);
    parsed.savedCountExtras = json.value("savedCountExtras", true);
    parsed.savedOffsetX = json.value("savedOffsetX", parsed.savedOffsetX);
    parsed.savedOffsetY = json.value("savedOffsetY", parsed.savedOffsetY);
    parsed.savedOffsetZ = json.value("savedOffsetZ", parsed.savedOffsetZ);
    parsed.savedLayerDisplayMode = json.value("savedLayerDisplayMode", parsed.savedLayerDisplayMode);
    parsed.savedDisplayLayer = json.value("savedDisplayLayer", parsed.savedDisplayLayer);
    parsed.savedLayerAxis = json.value("savedLayerAxis", parsed.savedLayerAxis);
    parsed.savedStructurePath = json.value("savedStructurePath", parsed.savedStructurePath);
    out = std::move(parsed);
    noteSettingsLoadFinished(path, SettingsLoadStatus::Loaded);
    return true;
    } catch (...) {
        auto const status = phase == Phase::Reading ? SettingsLoadStatus::Unreadable
            : phase == Phase::UnsupportedVersion ? SettingsLoadStatus::UnsupportedVersion
            : SettingsLoadStatus::Invalid;
        noteSettingsLoadFinished(path, status);
        throw;
    }
}

void saveSettingsFile(std::filesystem::path const& path, Settings const& settings) {
    if (settingsSaveBlocked(path)) {
        throw std::runtime_error("既存の配置ファイルを読み込めなかったため、上書き保存を拒否しました");
    }
    std::error_code error;
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), error);
    if (error) throw std::runtime_error(error.message());

    nlohmann::ordered_json json{
        {"version", kSettingsSchemaVersion},
        {"lastStructurePath", settings.lastStructurePath},
        {"language", settings.language},
        {"uiScale", settings.uiScale},
        {"opacity", settings.opacity},
        {"correctionFillOpacity", settings.correctionFillOpacity},
        {"correctionOutlineOpacity", settings.correctionOutlineOpacity},
        {"comparisonStrength", projection::detail::normalizeComparisonStrength(settings.comparisonStrength)},
        {"correctionOutlineWidth", projection::detail::normalizeCorrectionOutlineWidth(settings.correctionOutlineWidth)},
        {"structureBoundsEnabled", settings.structureBoundsEnabled},
        {"regionBoundsEnabled", settings.regionBoundsEnabled},
        {"correctionSeeThrough", settings.correctionSeeThrough},
        {"missingSeeThrough", settings.missingSeeThrough},
        {"experimentalConsent", settings.experimentalConsent},
        {"clientOnlyGrabEnabled", settings.clientOnlyGrabEnabled},
        {"clientOnlyGrabModifiers", settings.clientOnlyGrabModifiers},
        {"materialHudEnabled", settings.materialHudEnabled},
        {"materialHudPosition", settings.materialHudPosition},
        {"manualPlacementAllowedItems", place::detail::normalizeManualPlacementAllowedItems(
            settings.manualPlacementAllowedItems).value_or(std::vector<std::string>{})},
        {"placementRadius", settings.placementRadius},
        {"easyPlaceColumnDepth", std::clamp(settings.easyPlaceColumnDepth, 1, 4)},
        {"fastRestriction",std::clamp(settings.fastRestriction,0,3)},
        {"fastRetain",settings.fastRetain},
        {"easyPlaceMaxPerTick", std::clamp(settings.easyPlaceMaxPerTick, 1, 4)},
        {"autoPlacementBreakCooldownSeconds", settings.autoPlacementBreakCooldownSeconds},
        {"hudEnabled", settings.hudEnabled},
        {"hudShowFileName", settings.hudShowFileName},
        {"hudShowLayer", settings.hudShowLayer},
        {"hudShowOverallProgress", settings.hudShowOverallProgress},
        {"hudShowProgress", settings.hudShowProgress},
        {"hudShowWrongState", settings.hudShowWrongState},
        {"hudShowWrongType", settings.hudShowWrongType},
        {"hudShowExtraBlocks", settings.hudShowExtraBlocks},
        {"hudShowProjectedBlockName", settings.hudShowProjectedBlockName},
        {"hudPosition", settings.hudPosition},
        {"hudLayouts", nlohmann::json::array({
            {{"custom",settings.hudLayouts[0].custom},{"x",settings.hudLayouts[0].x},{"y",settings.hudLayouts[0].y},{"scale",settings.hudLayouts[0].scale},{"anchor",settings.hudLayouts[0].anchor}},
            {{"custom",settings.hudLayouts[1].custom},{"x",settings.hudLayouts[1].x},{"y",settings.hudLayouts[1].y},{"scale",settings.hudLayouts[1].scale},{"anchor",settings.hudLayouts[1].anchor}}})},
        {"guiHotkey", settings.guiHotkey},
        {"guiHotkeyModifiers", settings.guiHotkeyModifiers},
        {"layerIncreaseHotkey", settings.layerIncreaseHotkey},
        {"layerDecreaseHotkey", settings.layerDecreaseHotkey},
        {"layerIncreaseHotkeyModifiers", settings.layerIncreaseHotkeyModifiers},
        {"layerDecreaseHotkeyModifiers", settings.layerDecreaseHotkeyModifiers},
        {"loadProjectionHotkey", settings.loadProjectionHotkey},
        {"loadProjectionHotkeyModifiers", settings.loadProjectionHotkeyModifiers},
        {"closeProjectionHotkey", settings.closeProjectionHotkey},
        {"closeProjectionHotkeyModifiers", settings.closeProjectionHotkeyModifiers},
        {"toggleManualHotkey", settings.toggleManualHotkey},
        {"toggleManualHotkeyModifiers", settings.toggleManualHotkeyModifiers},
        {"toggleEasyPlaceHotkey", settings.toggleEasyPlaceHotkey},
        {"toggleEasyPlaceHotkeyModifiers", settings.toggleEasyPlaceHotkeyModifiers},
        {"toggleRangePlaceHotkey", settings.toggleRangePlaceHotkey},
        {"toggleRangePlaceHotkeyModifiers", settings.toggleRangePlaceHotkeyModifiers},
        {"toggleEasyPlaceMultiHotkey", settings.toggleEasyPlaceMultiHotkey},
        {"toggleEasyPlaceMultiHotkeyModifiers", settings.toggleEasyPlaceMultiHotkeyModifiers},
        {"placementMode", place::isValidPlacementMode(settings.placementMode)
            ? settings.placementMode : 0},
        {"altWheelOffsetEnabled", settings.projectionOffsetWheelEnabled},
        {"projectionOffsetModifiers", normalizeProjectionOffsetModifiers(settings.projectionOffsetModifiers)},
        {"moveLeftHotkey", settings.moveHotkeys[0]},
        {"moveRightHotkey", settings.moveHotkeys[1]},
        {"moveForwardHotkey", settings.moveHotkeys[2]},
        {"moveBackwardHotkey", settings.moveHotkeys[3]},
        {"moveUpHotkey", settings.moveHotkeys[4]},
        {"moveDownHotkey", settings.moveHotkeys[5]},
        {"moveLeftHotkeyModifiers", settings.moveHotkeyModifiers[0]},
        {"moveRightHotkeyModifiers", settings.moveHotkeyModifiers[1]},
        {"moveForwardHotkeyModifiers", settings.moveHotkeyModifiers[2]},
        {"moveBackwardHotkeyModifiers", settings.moveHotkeyModifiers[3]},
        {"moveUpHotkeyModifiers", settings.moveHotkeyModifiers[4]},
        {"moveDownHotkeyModifiers", settings.moveHotkeyModifiers[5]},
        {"hasSavedProjection", settings.hasSavedProjection},
        {"savedAnchorX", settings.savedAnchorX},
        {"savedAnchorY", settings.savedAnchorY},
        {"savedAnchorZ", settings.savedAnchorZ},
        {"savedStructurePath", settings.savedStructurePath},
        {"savedRotation", settings.savedRotation},
        {"savedMirror", settings.savedMirror},
        {"savedVisible", settings.savedVisible}, {"savedCountExtras", settings.savedCountExtras},
        {"savedOffsetX", settings.savedOffsetX},
        {"savedOffsetY", settings.savedOffsetY},
        {"savedOffsetZ", settings.savedOffsetZ},
        {"savedLayerDisplayMode", settings.savedLayerDisplayMode},
        {"savedDisplayLayer", settings.savedDisplayLayer},
        {"savedLayerAxis", settings.savedLayerAxis}
    };
    for (std::size_t index=0;index<input::kDirectMenuHotkeyCount;++index) {
        json[input::kDirectMenuSettingKeys[index]]=settings.directMenuHotkeys[index];
        json[input::kDirectMenuModifierKeys[index]]=settings.directMenuHotkeyModifiers[index];
    }
    // Serialize before touching the destination: invalid UTF-8/allocations can
    // throw. Replacement occurs only after a complete, flushed write succeeds.
    writeAtomically(path, json.dump(2));
    noteSettingsLoadFinished(path, SettingsLoadStatus::Loaded);
}

} // namespace lholo::settings
