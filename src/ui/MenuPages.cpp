// LHolo - Fluent-style menu pages

#include "ui/MenuPages.h"
#include "ui/RadialMenu.h"
#include "ui/HotkeyFormat.h"
#include "ui/MaterialsPage.h"
#include "ui/PresentationText.h"
#include "projection/core/ComparisonStyle.h"

#include "structure/LayerDisplayTypes.h"
#include "structure/capture/CaptureBounds.h"
#include "ui/MenuWidgets.h"
#include "ui/ManualPlacementSettings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "place/FastPlacementSession.h"
namespace lholo::ui {

char const* pageName(MenuPage page) {
    // Sized by kMenuPageCount. A page added without a label leaves the "no
    // message" sentinel behind, which the assertion below rejects: a missing
    // initializer alone would only be value-initialized, not diagnosed.
    static constexpr std::array<i18n::TextKey, kMenuPageCount> kPageKeys{
        i18n::TextKey::PageFiles,
        i18n::TextKey::PageCreateStructure,
        i18n::TextKey::PageTransform,
        i18n::TextKey::PageRender,
        i18n::TextKey::PageHud,
        i18n::TextKey::PageHotkeys,
        i18n::TextKey::PageInterface,
        i18n::TextKey::PageExperimental,
        i18n::TextKey::PagePlaced,
        i18n::TextKey::PageVerification,
        i18n::TextKey::PageMaterials
    };
    constexpr auto allPagesNamed
        = [](std::array<i18n::TextKey, kMenuPageCount> const& keys) constexpr {
              for (auto key : keys) {
                  if (key == i18n::TextKey::None) return false;
              }
              return true;
          };
    static_assert(allPagesNamed(kPageKeys), "every MenuPage needs a navigation label");
    auto const index = static_cast<std::size_t>(page);
    return index < kPageKeys.size() ? i18n::tr(kPageKeys[index]) : "";
}

std::string materialPopupName() {
    return std::string{i18n::tr(i18n::TextKey::MaterialListTitle)} + "###LHoloMaterialList";
}

using CaptureCoordinateText = std::array<std::array<char, 16>, 3>;

struct CaptureInputState {
    std::uint64_t        revision{std::numeric_limits<std::uint64_t>::max()};
    CaptureCoordinateText first{};
    CaptureCoordinateText second{};
};

CaptureInputState gCaptureInputState;

void setCaptureCoordinateText(CaptureCoordinateText& text, CapturePointModel const& point) {
    for (auto& coordinate : text) coordinate.fill('\0');
    if (!point.set) return;
    std::snprintf(text[0].data(), text[0].size(), "%d", point.x);
    std::snprintf(text[1].data(), text[1].size(), "%d", point.y);
    std::snprintf(text[2].data(), text[2].size(), "%d", point.z);
}

void syncCaptureInputState(MenuModel const& model) {
    if (gCaptureInputState.revision == model.captureRevision) return;
    setCaptureCoordinateText(gCaptureInputState.first, model.capture.first);
    setCaptureCoordinateText(gCaptureInputState.second, model.capture.second);
    gCaptureInputState.revision = model.captureRevision;
}

bool parseCaptureCoordinate(std::array<char, 16> const& text, int& value) {
    std::string_view const input{text.data()};
    if (input.empty()) return false;
    auto const [end, error] = std::from_chars(input.data(), input.data() + input.size(), value);
    return error == std::errc{} && end == input.data() + input.size();
}


int maxLayer(MenuModel const& model) {
    if (structure::layerAxisFromInt(model.layerAxis) == structure::LayerAxis::Material) {
        return std::max(0, model.materialCount - 1);
    }
    auto const axis=structure::layerAxisFromInt(model.layerAxis);
    auto const size=structure::PlacementTransform{{model.sizeX,model.sizeY,model.sizeZ},{},model.rotation,model.mirror}.placedSize();
    return std::max(0,(axis==structure::LayerAxis::X ? model.maxLayerX+1 : structure::layerCount(size,axis))-1);
}

// The one binding editor in the menu. Every editable HotkeyId slot is listed
// here on the Hotkeys page; feature pages keep only their non-binding settings
// and never render a second copy of these controls. The control IDs are stable,
// so a rebind request always targets the same slot the controller persists.
void renderHotkeyControls(HotkeyRow const& hotkey, MenuActions const& actions,
    float preferredBindingWidth) {
    auto const bindingPadding = ImGui::GetStyle().FramePadding.x * 2.0f;
    auto const clearWidth = ImGui::CalcTextSize(i18n::tr(i18n::TextKey::ButtonClearHotkey)).x
        + ImGui::GetStyle().FramePadding.x * 2.0f;
    auto const resetWidth=ImGui::CalcTextSize(i18n::tr(i18n::TextKey::ButtonResetHotkey)).x
        + ImGui::GetStyle().FramePadding.x*2.0f;
    auto const available = ImGui::GetContentRegionAvail().x;
    auto const controlSpacing = ImGui::GetStyle().ItemSpacing.x;
    auto const minimumBinding=ImGui::CalcTextSize("---").x+bindingPadding;
    bool const stacked=available<minimumBinding+resetWidth+clearWidth+controlSpacing*2;
    auto const bindWidth=stacked?std::max(1.f,available):std::min(preferredBindingWidth,
        std::max(1.f,available-resetWidth-clearWidth-controlSpacing*2));
    std::string bindLabel = hotkey.capturing
        ? i18n::tr(i18n::TextKey::HintPressKeys)
        : hotkey.display;
    bindLabel += "###HotkeyBind";
    if (ImGui::Button(bindLabel.c_str(), ImVec2(bindWidth, 0.0f))
        && !hotkey.capturing && actions.beginHotkeyCapture) {
        actions.beginHotkeyCapture(hotkey.id);
    }
    if(!stacked)ImGui::SameLine();
    std::string const resetLabel = std::string{i18n::tr(i18n::TextKey::ButtonResetHotkey)}
        + "###HotkeyReset";
    if (ImGui::Button(resetLabel.c_str()) && actions.resetHotkey) {
        actions.resetHotkey(hotkey.id);
    }
    if(!stacked || available>=resetWidth+clearWidth+controlSpacing)ImGui::SameLine();
    std::string const clearLabel = std::string{i18n::tr(i18n::TextKey::ButtonClearHotkey)}
        + "###HotkeyClear";
    if (ImGui::Button(clearLabel.c_str()) && actions.clearHotkey) {
        actions.clearHotkey(hotkey.id);
    }
    if(!hotkey.conflict.empty()) {
        auto const conflictKey = hotkey.conflictDirect
            ? i18n::TextKey::HotkeyRouteConflict
            : i18n::TextKey::HotkeyConflict;
        ImGui::TextWrapped(i18n::tr(conflictKey),hotkey.conflict.c_str());
    }
    if(hotkey.reserved)ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::HotkeyRouteReserved));
}

// Read-only shortcut reminder for a feature page. It shows the binding that is
// edited on the Hotkeys page and never offers a bind/reset/clear control here.
// The display text is already resolved by the controller, so this cannot change
// a stored key just by being rendered.
void renderHotkeySummary(MenuModel const& model, HotkeyId id) {
    auto const it = std::find_if(model.hotkeys.begin(), model.hotkeys.end(),
        [id](HotkeyRow const& row) { return row.id == id; });
    if (it == model.hotkeys.end()) return;
    ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s: %s",it->label.c_str(),it->display.c_str());
    ImGui::PopStyleColor();
}

// Projection-offset wheel switch. Its wheel modifier is a key configuration and
// lives on the Hotkeys page; the on/off switch stays with the projection offset
// controls because it enables a movement feature, not a binding. Alt stays
// mandatory in the stored chord: Ctrl-only/Shift-only would steal sprint/sneak
// wheel scrolling.
void renderProjectionOffsetSwitch(MenuModel& model, UiMetrics const& metrics) {
    renderCheckboxRow(
        "##ProjectionOffsetWheel",
        i18n::tr(i18n::TextKey::CheckboxAltWheelOffset),
        model.projectionOffsetWheelEnabled,
        metrics
    );
}

// Projection-offset wheel modifier chord (part of the Hotkeys page).
void renderProjectionOffsetGesture(MenuModel& model, UiMetrics const& metrics) {
    ImGui::BeginDisabled(!model.projectionOffsetWheelEnabled);
    {
        std::array<std::string, kWheelGestureMasks.size()> names;
        std::array<char const*, kWheelGestureMasks.size()> labels{};
        for (std::size_t index = 0; index < kWheelGestureMasks.size(); ++index) {
            // The trigger is always the wheel, so only the chord is listed.
            names[index] = kWheelGestureMasks[index] == 0
                ? i18n::tr(i18n::TextKey::KeyNotSet) : modifierChordName(kWheelGestureMasks[index]);
            labels[index] = names[index].c_str();
        }
        int selected = 0; // Alt, also the default
        for (std::size_t index = 0; index < kWheelGestureMasks.size(); ++index) {
            if (static_cast<unsigned int>(model.projectionOffsetModifiers)
                == kWheelGestureMasks[index]) {
                selected = static_cast<int>(index);
                break;
            }
        }
        renderValueRow(i18n::tr(i18n::TextKey::LabelProjectionOffsetModifier), metrics, [&] {
            ImGui::SetNextItemWidth(adaptiveComboWidth(labels.data(), static_cast<int>(labels.size())));
            if (ImGui::Combo("##ProjectionOffsetModifier", &selected, labels.data(),
                    static_cast<int>(labels.size()))) {
                model.projectionOffsetModifiers
                    = static_cast<int>(kWheelGestureMasks[static_cast<std::size_t>(selected)]);
            }
        });
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HintProjectionOffsetModifier));
}

int grabGestureIndex(int modifiers) {
    for (std::size_t index = 0; index < kGrabGestureMasks.size(); ++index) {
        if (modifiers == kGrabGestureMasks[index]) return static_cast<int>(index);
    }
    return 1; // Alt, also the default; mirrors the settings migration.
}

std::string grabGestureDisplay(int modifiers) {
    if (modifiers == 0) return i18n::tr(i18n::TextKey::KeyNotSet);
    if (grabGestureIndex(modifiers) != 0
        && std::find(kGrabGestureMasks.begin(), kGrabGestureMasks.end(), modifiers)
            == kGrabGestureMasks.end()) {
        modifiers = kGrabGestureMasks[1];
    }
    return modifierChordName(static_cast<unsigned int>(modifiers)) + " + Right Click";
}

std::string wheelGestureDisplay(MenuModel const& model) {
    if (model.projectionOffsetModifiers == 0) return i18n::tr(i18n::TextKey::KeyNotSet);
    return modifierChordName(static_cast<unsigned int>(model.projectionOffsetModifiers))
        + " + Wheel";
}

// Material-grab gesture modifier (part of the Hotkeys page). Right mouse button
// is fixed; only the modifier chord is selectable, so there is one editable
// value rather than a second copy on the Experimental page.
void renderMaterialGrabGesture(MenuModel& model) {
    ImGui::TextUnformatted(i18n::tr(i18n::TextKey::SectionGrabMaterials));
    int selected = grabGestureIndex(model.clientOnlyGrabModifiers);
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x,
                                     ImGui::GetFontSize() * 21.0f));
    auto labels = kGrabGestureLabels;
    labels.back() = i18n::tr(i18n::TextKey::KeyNotSet);
    if (ImGui::Combo("##GrabMaterialsMouseGesture", &selected,
            labels.data(), static_cast<int>(labels.size()))) {
        model.clientOnlyGrabModifiers = kGrabGestureMasks[static_cast<std::size_t>(selected)];
    }
    ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HintGrabModifierGesture));
}

void renderPathRow(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    auto input = [&] {
        if (!model.pathBuffer || model.pathBufferSize == 0) return;
        auto const browseWidth = ImGui::CalcTextSize(i18n::tr(i18n::TextKey::ButtonBrowse)).x
            + ImGui::GetStyle().FramePadding.x * 2.0f;
        auto const width = std::max(
            0.0f,
            (metrics.compact ? ImGui::GetContentRegionAvail().x : fieldWidth(metrics))
                - browseWidth - ImGui::GetStyle().ItemSpacing.x
        );
        ImGui::SetNextItemWidth(width);
        ImGui::InputText(
            "##StructurePath",
            model.pathBuffer,
            model.pathBufferSize,
            model.blockOpeningInput ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_None
        );
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonBrowse)) && actions.browseStructure) {
            if (auto selected = actions.browseStructure(model.pathBuffer)) {
                std::snprintf(model.pathBuffer, model.pathBufferSize, "%s", selected->c_str());
            }
        }
    };
    if (metrics.compact) {
        ImGui::TextUnformatted(i18n::tr(i18n::TextKey::LabelStructurePath));
        input();
    } else {
        input();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(i18n::tr(i18n::TextKey::LabelStructurePath));
    }
}

void renderSchematicFilesSection(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    using namespace structure;
    auto const& snap = model.schematic;
    auto const tr = [](i18n::TextKey key){return i18n::tr(key);};
    renderSection("##SchematicFiles",tr(i18n::TextKey::SchematicFiles),metrics,[&] {
        ImGui::TextWrapped("%s",snap.library.c_str());
    ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::HintFilesHowTo));
        if(ImGui::Button(tr(i18n::TextKey::SchematicRefresh)) && actions.refreshSchematics)actions.refreshSchematics();
        ImGui::BeginDisabled(!snap.worldAvailable || !snap.session.writable);
        if(ImGui::Button(tr(i18n::TextKey::SchematicImport)) && actions.importSavedSchematic)actions.importSavedSchematic();
        if(ImGui::BeginChild("##SchematicFileList",ImVec2(0,ImGui::GetTextLineHeightWithSpacing()*5),ImGuiChildFlags_Borders)){
            ImGuiListClipper clip;clip.Begin(static_cast<int>(snap.files.size()));
            while(clip.Step())for(int i=clip.DisplayStart;i<clip.DisplayEnd;++i){
                auto const& file=snap.files[static_cast<std::size_t>(i)];ImGui::PushID(i);
                if(ImGui::SmallButton(tr(i18n::TextKey::SchematicPlace)) && actions.placeSchematic)actions.placeSchematic(file);
                ImGui::SameLine();ImGui::TextUnformatted(file.c_str());ImGui::PopID();
            }
        }ImGui::EndChild();ImGui::EndDisabled();
    });
}

void renderSharedTab(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    (void)metrics;
    auto const tr=[](i18n::TextKey key){return i18n::tr(key);};
    auto const role=static_cast<sync::Role>(model.syncRole);
    if(!model.syncAvailable){
        ImGui::TextWrapped("%s",tr(i18n::TextKey::SharedNotConnected));
    }else{
        ImGui::Text("%s: %s / %s",tr(i18n::TextKey::SharedStatus),sync::roleName(role),model.syncServerVersion.c_str());
    }
    if(ImGui::Button(tr(i18n::TextKey::SharedRefresh)) && actions.refreshShared)actions.refreshShared();
    auto const guard = model.sharedMutationGuard;
    ImGui::SameLine();
    if (guard && ImGui::Button(tr(guard->unlocked
            ? i18n::TextKey::SharedProtectionLock : i18n::TextKey::SharedProtectionUnlock))) {
        if (guard->unlocked) {
            // Re-locking also releases an active server edit lease.
            if (model.sharedEditView && model.sharedEditView->draftReady && actions.cancelSharedEdit)
                actions.cancelSharedEdit(model.sharedEditView->placementId);
            guard->lock();
        } else {
            guard->unlock();
        }
    }
    if (guard) ImGui::TextDisabled("%s", tr(guard->unlocked
        ? i18n::TextKey::SharedProtectionUnprotected : i18n::TextKey::SharedProtectionProtected));
    ImGui::SameLine();
    bool const canShare=model.syncAvailable && role!=sync::Role::Viewer && model.schematic.session.document.selected!=0;
    ImGui::BeginDisabled(!canShare);
    if(ImGui::Button(tr(i18n::TextKey::SharedShare)) && actions.shareLocalPlacement)actions.shareLocalPlacement();
    ImGui::EndDisabled();

    if(model.sharedItems.empty()){
        ImGui::TextWrapped("%s",tr(i18n::TextKey::SharedEmpty));
    }else{
        if(ImGui::BeginChild("##SharedCatalog",ImVec2(0,ImGui::GetTextLineHeightWithSpacing()*10),ImGuiChildFlags_Borders)){
            for(auto const& item:model.sharedItems){
                ImGui::PushID(item.placementId.toString().c_str());
                ImGui::TextUnformatted(item.displayName.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("%s  D%d  [%lld,%lld,%lld]",sync::schematicFormatName(item.format),item.dimension,
                                    static_cast<long long>(item.originX),static_cast<long long>(item.originY),static_cast<long long>(item.originZ));
                if(ImGui::SmallButton(tr(i18n::TextKey::SharedLoad)) && actions.loadShared)actions.loadShared(item.placementId);
                ImGui::SameLine();
                if(ImGui::SmallButton(tr(i18n::TextKey::SharedDownload)) && actions.downloadShared)actions.downloadShared(item.placementId);
                ImGui::SameLine();
                bool const canEdit=model.syncAvailable && role!=sync::Role::Viewer
                    && guard && guard->unlocked;
                ImGui::BeginDisabled(!canEdit);
                if(ImGui::SmallButton(tr(i18n::TextKey::SharedEdit)) && actions.editShared)
                    actions.editShared(item.placementId);
                ImGui::SameLine();
                if(ImGui::SmallButton(tr(i18n::TextKey::SharedDelete)) && actions.deleteShared)
                    ImGui::OpenPopup("##ConfirmSharedDelete");
                ImGui::EndDisabled();
                // Distinct modal confirmation: a single mistaken Delete click
                // never sends a destructive request.
                if(ImGui::BeginPopupModal("##ConfirmSharedDelete",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
                    ImGui::TextWrapped("%s",tr(i18n::TextKey::SharedDeleteConfirmMessage));
                    ImGui::TextUnformatted(item.displayName.c_str());
                    ImGui::Separator();
                    ImGui::BeginDisabled(!canEdit);
                    if(ImGui::Button(tr(i18n::TextKey::SharedDeleteConfirmApply)) && actions.deleteShared){
                        actions.deleteShared(item.placementId);
                        guard->lock();
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    if(ImGui::Button(tr(i18n::TextKey::SharedDeleteConfirmCancel)))
                        ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
                if(model.sharedEditView && model.sharedEditView->editing(item.placementId)){
                    auto& draft=*model.sharedEditView;
                    auto const editPhase=static_cast<sync::EditPhase>(model.syncEditPhase);
                    renderSection("##SharedEditPanel",tr(i18n::TextKey::SharedEditTitle),metrics,[&]{
                        ImGui::TextWrapped("%s",tr(i18n::TextKey::SharedEditHint));
                        ImGui::BeginDisabled(!canEdit);
                        char editName[129]{};std::snprintf(editName,sizeof(editName),"%s",draft.name.c_str());
                        renderValueRow(tr(i18n::TextKey::LabelPlacementName),metrics,[&]{
                            if(ImGui::InputText("##SharedEditName",editName,sizeof(editName)))draft.name=editName;
                        });
                        renderValueRow("X",metrics,[&]{ImGui::InputScalar("##SharedEditX",ImGuiDataType_S64,&draft.x);});
                        renderValueRow("Y",metrics,[&]{ImGui::InputScalar("##SharedEditY",ImGuiDataType_S64,&draft.y);});
                        renderValueRow("Z",metrics,[&]{ImGui::InputScalar("##SharedEditZ",ImGuiDataType_S64,&draft.z);});
                        char const* editRotations[]{"0","90","180","270"};
                        char const* editMirrors[]{tr(i18n::TextKey::ComboMirrorNone),"X","Z"};
                        renderValueRow(tr(i18n::TextKey::LabelRotation),metrics,[&]{ImGui::Combo("##SharedEditRotation",&draft.rotation,editRotations,4);});
                        renderValueRow(tr(i18n::TextKey::LabelMirror),metrics,[&]{ImGui::Combo("##SharedEditMirror",&draft.mirror,editMirrors,3);});
                        ImGui::EndDisabled();
                        ImGui::TextWrapped("%s: %s",tr(i18n::TextKey::SharedEditState),tr(editPhaseTextKey(editPhase)));
                        if(!model.syncEditMessage.empty())ImGui::TextWrapped("%s",model.syncEditMessage.c_str());
                        bool const editArmed = guard && guard->commitArmed(item.placementId,draft);
                        ImGui::BeginDisabled(!canEdit || !canCommitEdit(editPhase));
                        if(ImGui::Button(tr(editArmed
                                ? i18n::TextKey::SharedEditConfirm
                                : i18n::TextKey::SharedEditReview))
                            && canEdit && canCommitEdit(editPhase) && actions.commitSharedEdit
                            && guard->approveCommit(item.placementId,draft)) {
                            actions.commitSharedEdit(item.placementId);
                        }
                        ImGui::EndDisabled();
                        if(editArmed) ImGui::TextDisabled("%s",tr(i18n::TextKey::SharedEditConfirmHint));
                        ImGui::SameLine();
                        if(ImGui::Button(tr(i18n::TextKey::SharedEditCancel)) && actions.cancelSharedEdit)actions.cancelSharedEdit(item.placementId);
                    });
                }
                ImGui::Separator();
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    ImGui::TextWrapped("%s",tr(i18n::TextKey::SharedHint));
}

void renderSchematicsPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    using namespace structure;
    auto const tr=[](i18n::TextKey key){return i18n::tr(key);};
    // A single mode selection, above the long placement editor, is reachable
    // without leaving the selected schematic or scrolling past region details.
    renderSection("##BuildModeQuick",tr(i18n::TextKey::SectionAssistedPlacement),metrics,[&]{
        renderPlacementModeSelector(model,metrics);
    });
    auto const& snap=model.schematic;
    auto const& placements=snap.session.document;
    if(!snap.status.empty())ImGui::TextWrapped("%s",presentationStatus(snap.status).c_str());
    if(!snap.session.status.empty())ImGui::TextWrapped("%s",presentationStatus(snap.session.status).c_str());
    renderSection("##SchematicPlacements",tr(i18n::TextKey::SchematicPlacements),metrics,[&] {
    ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::HintPlacedHowTo));
        renderHotkeySummary(model, HotkeyId::OpenPlaced);
        ImGui::Separator();
        ImGui::BeginDisabled(!snap.worldAvailable || !snap.session.writable);
        if(ImGui::Button(tr(i18n::TextKey::SchematicDeselect)) && actions.selectPlacement)actions.selectPlacement(0);
        for(auto const& p:placements.placements){
            ImGui::PushID(std::to_string(p.id).c_str());
            if(ImGui::Selectable(p.name.c_str(),placements.selected==p.id) && actions.selectPlacement)actions.selectPlacement(p.id);
            ImGui::PopID();
        }
        auto const selected = std::find_if(placements.placements.begin(),placements.placements.end(),[&](auto const& p){return p.id==placements.selected;});
        if(selected!=placements.placements.end()){
            auto p=*selected;
            if(ImGui::Button(tr(i18n::TextKey::SchematicMove)) && actions.movePlacementToFeet)actions.movePlacementToFeet(p.id);
            if(!metrics.compact)ImGui::SameLine();
            ImGui::BeginDisabled(!snap.sourceWorldOrigin);
            if(ImGui::Button("元の座標に配置") && actions.movePlacementToSourceOrigin)
                actions.movePlacementToSourceOrigin(p.id);
            ImGui::EndDisabled();
            if(!metrics.compact)ImGui::SameLine();
            if(ImGui::Button(tr(i18n::TextKey::SchematicDelete)) && actions.deletePlacement)actions.deletePlacement(p.id);
            if(snap.sourceWorldOrigin){
                auto const& v=*snap.sourceWorldOrigin;
                ImGui::TextDisabled("mcstructure origin: X %lld / Y %lld / Z %lld",
                    static_cast<long long>(v.x),static_cast<long long>(v.y),
                    static_cast<long long>(v.z));
                if(v.x==0 && v.y==0 && v.z==0)
                    ImGui::TextDisabled("注意: (0,0,0) はエクスポート時の初期値の場合があります");
            }else{
                ImGui::TextDisabled("元座標のないファイル、または未読み込みの配置では使用できません");
            }
            char name[129]{};std::snprintf(name,sizeof(name),"%s",p.name.c_str());
            renderValueRow(tr(i18n::TextKey::LabelPlacementName),metrics,[&]{if(ImGui::InputText("##PlacementName",name,sizeof(name)))p.name=name;});
            auto coordinate = [&](char const* label,char const* id,std::int64_t& value){
                renderValueRow(label,metrics,[&]{ImGui::InputScalar(id,ImGuiDataType_S64,&value);});
            };
            coordinate("X","##PlacementX",p.origin.x);coordinate("Y","##PlacementY",p.origin.y);coordinate("Z","##PlacementZ",p.origin.z);
            char const* rotations[]{"0","90","180","270"};char const* mirrors[]{tr(i18n::TextKey::ComboMirrorNone),"X","Z"};
            renderValueRow(tr(i18n::TextKey::LabelRotation),metrics,[&]{ImGui::Combo("##PlacementRotation",&p.rotation,rotations,4);});
            renderValueRow(tr(i18n::TextKey::LabelMirror),metrics,[&]{ImGui::Combo("##PlacementMirror",&p.mirror,mirrors,3);});
            renderCheckboxRow("##PlacementVisible",tr(i18n::TextKey::SchematicVisible),p.visible,metrics);
            renderCheckboxRow("##PlacementExtras",tr(i18n::TextKey::SchematicExtras),p.countExtras,metrics);
            char const* axes[]{tr(i18n::TextKey::ComboLayerAxisY),tr(i18n::TextKey::ComboLayerAxisX),tr(i18n::TextKey::ComboLayerAxisMaterial),tr(i18n::TextKey::LayerBottomToTop),tr(i18n::TextKey::LayerTopToBottom),tr(i18n::TextKey::LayerWestToEast),tr(i18n::TextKey::LayerEastToWest),tr(i18n::TextKey::LayerNorthToSouth),tr(i18n::TextKey::LayerSouthToNorth)};
            int axis=toInt(p.layerAxis),mode=toInt(p.layerMode);
            char const* modes[]{tr(i18n::TextKey::ComboRangeAll),tr(i18n::TextKey::ComboRangeSingle),tr(i18n::TextKey::ComboRangeUpToCurrent),tr(i18n::TextKey::ComboRangeFromCurrent)};
            renderValueRow(tr(i18n::TextKey::LabelLayerAxis),metrics,[&]{ImGui::Combo("##PlacementLayerAxis",&axis,axes,9);});p.layerAxis=layerAxisFromInt(axis);
            renderValueRow(tr(i18n::TextKey::LabelDisplayRange),metrics,[&]{ImGui::Combo("##PlacementLayerMode",&mode,modes,4);});p.layerMode=layerDisplayModeFromInt(mode);
            auto const size=PlacementTransform{{model.sizeX,model.sizeY,model.sizeZ},{},p.rotation,p.mirror}.placedSize();
            int const max=p.layerAxis==LayerAxis::Material?std::max(0,model.materialCount-1):std::max(0,(p.layerAxis==LayerAxis::X?model.sizeX:layerCount(size,p.layerAxis))-1);
            renderSteppedInt("PlacementLayer",tr(i18n::TextKey::LabelCurrentLayer),p.layer,0,max,metrics);
            ImGui::Separator();
            if(ImGui::CollapsingHeader("リージョン管理")){
            if(model.regionRows.empty()){
                ImGui::TextDisabled("設計図の読み込み後にリージョンを管理できます");
            } else {
                // Each checkbox stores an override of the source's enabled-by-
                // default behavior. Multiple checked regions render together.
                auto setRegion=[&](std::string const& name,bool enabled){
                    auto it=std::find_if(p.regions.begin(),p.regions.end(),
                        [&](auto const& setting){return setting.name==name;});
                    if(it!=p.regions.end() && it->area)it->enabled=enabled;
                    else if(enabled){
                        if(it!=p.regions.end())p.regions.erase(it);
                    }else if(it!=p.regions.end())it->enabled=false;
                    else p.regions.push_back({name,false});
                };
                auto const& selectedRegionName=snap.selectedRegion;
                if(ImGui::SmallButton("全ON")) {
                    for(auto const& r:model.regionRows)setRegion(r.name,true);
                }
                ImGui::SameLine();
                if(ImGui::SmallButton("全OFF")) {
                    for(auto const& r:model.regionRows)setRegion(r.name,false);
                }
                ImGui::SameLine();
                if(ImGui::SmallButton("選択のみ") && !selectedRegionName.empty()) {
                    for(auto const& r:model.regionRows)setRegion(r.name,r.name==selectedRegionName);
                }
                if(ImGui::BeginChild("##RegionList",ImVec2(0,ImGui::GetTextLineHeightWithSpacing()*std::min<std::size_t>(8,model.regionRows.size())+8),ImGuiChildFlags_Borders)){
                    for(auto const& r:model.regionRows){
                        ImGui::PushID(r.name.c_str());
                        auto const it=std::find_if(p.regions.begin(),p.regions.end(),
                            [&](auto const& setting){return setting.name==r.name;});
                        bool enabled=it==p.regions.end() || it->enabled;
                        if(ImGui::Checkbox("##Enabled",&enabled))setRegion(r.name,enabled);
                        ImGui::SameLine();
                        // The full remaining row is the region selector. The former
                        // trailing SmallButton fell outside narrow menu columns,
                        // making it appear as though region selection did nothing.
                        auto const regionLabel = r.name + "  (" +
                            std::to_string(r.sizeX) + " x " +
                            std::to_string(r.sizeY) + " x " +
                            std::to_string(r.sizeZ) + ")";
                        if(ImGui::Selectable(regionLabel.c_str(),selectedRegionName==r.name)
                            && actions.selectRegion)
                            actions.selectRegion(p.id,r.name);
                        if(r.custom){
                            auto it=std::find_if(p.regions.begin(),p.regions.end(),
                                [&](auto const& entry){return entry.name==r.name;});
                            if(it!=p.regions.end() && it->area) {
                                auto& b=*it->area;
                                ImGui::SetNextItemWidth(65);
                                ImGui::InputInt("X",&b.x,0);
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(65);
                                ImGui::InputInt("Y",&b.y,0);
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(65);
                                ImGui::InputInt("Z",&b.z,0);
                                ImGui::SetNextItemWidth(65);
                                ImGui::InputInt("幅",&b.sizeX,0);
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(65);
                                ImGui::InputInt("高さ",&b.sizeY,0);
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(65);
                                ImGui::InputInt("奥行",&b.sizeZ,0);
                                // Region bounds are source-local and cannot
                                // cross the source structure's dimensions.
                                b.x=std::clamp(b.x,0,std::max(0,model.sizeX-1));
                                b.y=std::clamp(b.y,0,std::max(0,model.sizeY-1));
                                b.z=std::clamp(b.z,0,std::max(0,model.sizeZ-1));
                                b.sizeX=std::clamp(b.sizeX,1,std::max(1,model.sizeX-b.x));
                                b.sizeY=std::clamp(b.sizeY,1,std::max(1,model.sizeY-b.y));
                                b.sizeZ=std::clamp(b.sizeZ,1,std::max(1,model.sizeZ-b.z));
                                if(ImGui::SmallButton("削除")){
                                    p.regions.erase(it);
                                    if(selectedRegionName==r.name && actions.selectRegion)actions.selectRegion(p.id,r.name);
                                }
                            }
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndChild();
                if(!selectedRegionName.empty()) {
                    auto const region=std::find_if(model.regionRows.begin(),
                        model.regionRows.end(),[&](auto const& r) {
                            return r.name==selectedRegionName;
                        });
                    if(region!=model.regionRows.end()) {
                        PlacementTransform transform{
                            {model.sizeX,model.sizeY,model.sizeZ},
                            p.origin,p.rotation,p.mirror};
                        auto const start=transform.toWorld(
                            {region->x,region->y,region->z});
                        auto const finish=transform.toWorld({
                            static_cast<std::int64_t>(region->x)+region->sizeX-1,
                            static_cast<std::int64_t>(region->y)+region->sizeY-1,
                            static_cast<std::int64_t>(region->z)+region->sizeZ-1});
                        ImGui::TextWrapped("選択中: %s",selectedRegionName.c_str());
                        ImGui::TextWrapped("ワールド座標: X %lld～%lld / Y %lld～%lld / Z %lld～%lld",
                            static_cast<long long>(std::min(start.x,finish.x)),
                            static_cast<long long>(std::max(start.x,finish.x)),
                            static_cast<long long>(std::min(start.y,finish.y)),
                            static_cast<long long>(std::max(start.y,finish.y)),
                            static_cast<long long>(std::min(start.z,finish.z)),
                            static_cast<long long>(std::max(start.z,finish.z)));
                    }
                }
                if(model.regionSupportsCustom) {
                    auto const count=std::count_if(p.regions.begin(),p.regions.end(),
                        [](auto const& r){return r.area.has_value();});
                    ImGui::BeginDisabled(count>=4);
                    if(ImGui::SmallButton("領域を追加（最大4個）")) {
                        std::string name;
                        for(int n=1;n<=100;++n){
                            auto candidate="region-"+std::to_string(n);
                            if(std::none_of(p.regions.begin(),p.regions.end(),
                                [&](auto const& r){return r.name==candidate;})){
                                name=std::move(candidate);break;
                            }
                        }
                        if(!name.empty()) {
                            RegionArea area{0,0,0,std::min(8,model.sizeX),
                                std::min(8,model.sizeY),std::min(8,model.sizeZ)};
                            // Reuse the existing two-point capture tool.
                            // World AABB is transformed back into source-local
                            // coordinates before constructing the region.
                            if(model.capture.first.set && model.capture.second.set){
                                PlacementTransform transform{
                                    {model.sizeX,model.sizeY,model.sizeZ},
                                    p.origin,p.rotation,p.mirror};
                                auto a=transform.toLocal({
                                    model.capture.first.x,model.capture.first.y,model.capture.first.z});
                                auto b=transform.toLocal({
                                    model.capture.second.x,model.capture.second.y,model.capture.second.z});
                                auto x0=std::min(a.x,b.x),y0=std::min(a.y,b.y),z0=std::min(a.z,b.z);
                                auto x1=std::max(a.x,b.x),y1=std::max(a.y,b.y),z1=std::max(a.z,b.z);
                                if(x0>=0 && y0>=0 && z0>=0 &&
                                    x1<model.sizeX && y1<model.sizeY && z1<model.sizeZ){
                                    area={static_cast<int>(x0),static_cast<int>(y0),
                                        static_cast<int>(z0),static_cast<int>(x1-x0+1),
                                        static_cast<int>(y1-y0+1),static_cast<int>(z1-z0+1)};
                                }
                            }
                            p.regions.push_back({name,true,area});
                            if(actions.selectRegion)actions.selectRegion(p.id,name);
                        }
                    }
                    ImGui::EndDisabled();
                    ImGui::TextDisabled("範囲は設計図内座標。作成前に2点選択しておくと、その範囲から作成します。");
                }
                ImGui::TextDisabled("ONの複数領域を同時表示・設置・検証対象にします");
            }
            } // region controls
            if(p!=*selected && actions.editPlacement)actions.editPlacement(p,snap.session.revision);
        }
        ImGui::EndDisabled();
    });
    if(placements.selected && ImGui::Button(tr(i18n::TextKey::PageVerification)))model.page=MenuPage::Verification;
    if(ImGui::CollapsingHeader(tr(i18n::TextKey::PageTransform)))renderTransformPage(model,actions,metrics,false);
    if(ImGui::CollapsingHeader(tr(i18n::TextKey::PageExperimental))){
        renderExperimentalPage(model,actions,metrics,false);
        renderManualPlacementSettings(model,metrics);
    }
    // Retain the existing editor, including its own draft lifecycle.
    renderProjectionEditSection(model,actions,metrics);
}

// Projection editing (LH-03/04/05). The section only collects intent; every
// mutation runs through structure::edit on the game tick thread, and the
// published blueprint is never modified in place.
ProjectionEditControlState projectionEditControls(
    MenuModel const& model,MenuActions const& actions
) {
    ProjectionEditControlState state;
    bool const hasBlock=!model.editBlockName.empty();
    state.set=static_cast<bool>(actions.editSetCell) && hasBlock;
    state.erase=static_cast<bool>(actions.editEraseCell);
    state.fill=static_cast<bool>(actions.editFillBox) && hasBlock;
    state.replace=static_cast<bool>(actions.editReplaceAll) && hasBlock;
    state.undo=static_cast<bool>(actions.editUndo) && model.editCanUndo;
    state.redo=static_cast<bool>(actions.editRedo) && model.editCanRedo;
    state.commit=static_cast<bool>(actions.editCommit) && model.editCount>0;
    state.discard=static_cast<bool>(actions.editDiscard) && model.editCount>0;
    state.save=static_cast<bool>(actions.editSave) && model.editCanSave;
    return state;
}

void renderProjectionEditSection(MenuModel& model,MenuActions const& actions,UiMetrics const& metrics) {
    using namespace structure;
    auto const tr=[](i18n::TextKey key){return i18n::tr(key);};
    if(!model.hasLoadedStructure)return;
    auto const controls=projectionEditControls(model,actions);
    renderSection("##ProjectionEdit",tr(i18n::TextKey::EditTitle),metrics,[&] {
        ImGui::TextWrapped("%s",tr(i18n::TextKey::EditHint));
        ImGui::TextDisabled("%s: %zu",tr(i18n::TextKey::EditPending),
            static_cast<std::size_t>(model.editCount));
        // Cell coordinates are source-local, matching the region editor above.
        renderValueRow("X",metrics,[&]{ImGui::InputScalar("##EditX",ImGuiDataType_S32,&model.editX);});
        renderValueRow("Y",metrics,[&]{ImGui::InputScalar("##EditY",ImGuiDataType_S32,&model.editY);});
        renderValueRow("Z",metrics,[&]{ImGui::InputScalar("##EditZ",ImGuiDataType_S32,&model.editZ);});
        char blockName[128]{};std::snprintf(blockName,sizeof(blockName),"%s",model.editBlockName.c_str());
        renderValueRow(tr(i18n::TextKey::EditBlock),metrics,[&]{
            if(ImGui::InputText("##EditBlockName",blockName,sizeof(blockName)))model.editBlockName=blockName;
        });
        Cell const cell{model.editX,model.editY,model.editZ};
        ImGui::BeginDisabled(!controls.set);
        if(ImGui::Button(tr(i18n::TextKey::EditSet)) && controls.set)
            actions.editSetCell(cell,model.editBlockName);
        ImGui::EndDisabled();
        if(!metrics.compact)ImGui::SameLine();
        ImGui::BeginDisabled(!controls.erase);
        if(ImGui::Button(tr(i18n::TextKey::EditErase)) && controls.erase)
            actions.editEraseCell(cell);
        ImGui::EndDisabled();
        // Box fill uses the same two-point capture tool as the region editor.
        ImGui::BeginDisabled(!controls.fill);
        if(ImGui::Button(tr(i18n::TextKey::EditFill)) && controls.fill) {
            Cell minimum{model.editX,model.editY,model.editZ};
            Cell maximum{model.editX+1,model.editY+1,model.editZ+1};
            if(model.capture.first.set && model.capture.second.set) {
                auto const a=model.capture.first,b=model.capture.second;
                minimum={std::min(a.x,b.x),std::min(a.y,b.y),std::min(a.z,b.z)};
                maximum={std::max(a.x,b.x)+1,std::max(a.y,b.y)+1,std::max(a.z,b.z)+1};
            }
            actions.editFillBox(minimum,maximum,model.editBlockName);
        }
        ImGui::EndDisabled();
        ImGui::TextDisabled("%s",tr(i18n::TextKey::EditFillHint));
        ImGui::BeginDisabled(!controls.replace);
        if(ImGui::Button(tr(i18n::TextKey::EditReplace)) && controls.replace)
            actions.editReplaceAll(model.editReplaceFrom,model.editBlockName);
        ImGui::EndDisabled();
        if(!metrics.compact)ImGui::SameLine();
        char fromName[128]{};std::snprintf(fromName,sizeof(fromName),"%s",model.editReplaceFrom.c_str());
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("minecraft:deepslate_tiles").x);
        if(ImGui::InputText("##EditReplaceFrom",fromName,sizeof(fromName)))model.editReplaceFrom=fromName;
        ImGui::Separator();
        ImGui::BeginDisabled(!controls.undo);
        if(ImGui::Button(tr(i18n::TextKey::EditUndo)) && controls.undo)actions.editUndo();
        ImGui::EndDisabled();
        if(!metrics.compact)ImGui::SameLine();
        ImGui::BeginDisabled(!controls.redo);
        if(ImGui::Button(tr(i18n::TextKey::EditRedo)) && controls.redo)actions.editRedo();
        ImGui::EndDisabled();
        if(!metrics.compact)ImGui::SameLine();
        ImGui::BeginDisabled(!controls.commit);
        if(ImGui::Button(tr(i18n::TextKey::EditCommit)) && controls.commit)actions.editCommit();
        ImGui::EndDisabled();
        if(!metrics.compact)ImGui::SameLine();
        ImGui::BeginDisabled(!controls.discard);
        if(ImGui::Button(tr(i18n::TextKey::EditDiscard)) && controls.discard)actions.editDiscard();
        ImGui::EndDisabled();
        if(model.editCanUndo && !model.editUndoLabel.empty())
            ImGui::TextDisabled("%s: %s",tr(i18n::TextKey::EditUndo),model.editUndoLabel.c_str());
        ImGui::Separator();
        ImGui::BeginDisabled(!controls.save);
        if(ImGui::Button(tr(i18n::TextKey::EditSave)) && controls.save)actions.editSave();
        ImGui::EndDisabled();
        ImGui::TextDisabled("%s",tr(i18n::TextKey::EditSaveHint));
        // The save result is published as the session status; show it here too
        // so the user sees it without leaving the edit section.
        if(!model.status.empty())ImGui::TextWrapped("%s",model.status.c_str());
    });
}

void renderProjectionPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    ImGui::RadioButton(i18n::tr(i18n::TextKey::SharedTabLocal),&model.schematicsTab,0);
    ImGui::SameLine();
    ImGui::RadioButton(i18n::tr(i18n::TextKey::SharedTabShared),&model.schematicsTab,1);
    ImGui::Separator();
    if(model.schematicsTab==1){
        renderSharedTab(model,actions,metrics);
        return;
    }
    if(ImGui::Button(i18n::tr(i18n::TextKey::PagePlaced)))model.page=MenuPage::Schematics;
    renderSection(
        "##ProjectionFile", i18n::tr(i18n::TextKey::SectionProjectionFile), metrics, [&] {
        ImGui::TextWrapped("%s", model.status.c_str());
        ImGui::Spacing();
        renderPathRow(model, actions, metrics);
        ImGui::Spacing();
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonLoad)) && actions.loadStructure) {
            actions.loadStructure(model.pathBuffer ? model.pathBuffer : "");
        }
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonLoadAtSourceOrigin)) && actions.loadStructureAtSourceOrigin) {
            actions.loadStructureAtSourceOrigin(model.pathBuffer ? model.pathBuffer : "");
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr(i18n::TextKey::HintLoadAtSourceOrigin));
        if (!metrics.compact) ImGui::SameLine();
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonCloseProjection)) && actions.closeProjection) {
            actions.closeProjection();
        }
        if (!metrics.compact) ImGui::SameLine();
        if (ImGui::Button(i18n::tr(i18n::TextKey::MaterialListTitle))) {
            if (actions.requestMaterials) actions.requestMaterials();
            // Both the file-page button and the direct route open the same
            // functional materials work list.
            model.page = MenuPage::Materials;
        }
        ImGui::Spacing();
        if (model.hasSavedProjection) {
            if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonRestoreLastProjection))
                && actions.restoreProjection) {
                actions.restoreProjection();
            }
            ImGui::SameLine();
            ImGui::TextDisabled(
                i18n::tr(i18n::TextKey::LabelSavedOrigin),
                model.savedAnchorX,
                model.savedAnchorY,
                model.savedAnchorZ
            );
        } else {
            ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HintNoSavedProjection));
        }
        // The projection load/close/file and wheel-modifier bindings are edited
        // on the Hotkeys page. This page keeps the wheel on/off switch, which
        // enables the movement gesture rather than configuring a key.
        ImGui::Separator();
        renderHotkeySummary(model, HotkeyId::LoadProjection);
        renderHotkeySummary(model, HotkeyId::CloseProjection);
        renderHotkeySummary(model, HotkeyId::OpenFiles);
        ImGui::TextDisabled("%s: %s",
            i18n::tr(i18n::TextKey::LabelProjectionOffsetModifier),
            wheelGestureDisplay(model).c_str());
        renderProjectionOffsetSwitch(model, metrics);
    });
    renderSchematicFilesSection(model,actions,metrics);
}

bool renderCapturePoint(
    char const* id,
    i18n::TextKey title,
    CapturePointModel& point,
    CapturePointId pointId,
    CaptureCoordinateText& coordinateText,
    float coordinateWidth,
    MenuActions const& actions,
    UiMetrics const& metrics
) {
    ImGui::PushID(id);
    ImGui::TextUnformatted(i18n::tr(title));
    constexpr std::array<char const*, 3> axisNames{"X", "Y", "Z"};
    for (std::size_t index = 0; index < coordinateText.size(); ++index) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(axisNames[index]);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(coordinateWidth);
        ImGui::PushID(static_cast<int>(index));
        ImGui::InputText(
            "##Coordinate",
            coordinateText[index].data(),
            coordinateText[index].size(),
            ImGuiInputTextFlags_CharsDecimal
        );
        ImGui::PopID();
        if (index + 1 < coordinateText.size()) ImGui::SameLine();
    }
    int x{};
    int y{};
    int z{};
    auto const valid = parseCaptureCoordinate(coordinateText[0], x)
        && parseCaptureCoordinate(coordinateText[1], y)
        && parseCaptureCoordinate(coordinateText[2], z);
    if (valid) {
        point.set = true;
        point.x = x;
        point.y = y;
        point.z = z;
    }
    if (!metrics.compact) ImGui::SameLine();
    if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonUsePlayerPosition))
        && actions.usePlayerCapturePosition) {
        actions.usePlayerCapturePosition(pointId);
    }
    if (!valid) {
        if (!metrics.compact) ImGui::SameLine();
        ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::LabelNotSet));
    }
    ImGui::PopID();
    return valid;
}

void renderCreateStructurePage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    model.capture.mode=0;
    renderSection(
        "##CaptureSelection", i18n::tr(i18n::TextKey::SectionCaptureSelection), metrics, [&] {
        ImGui::TextWrapped("%s", model.captureStatus.c_str());
        syncCaptureInputState(model);
        auto coordinateWidth = ImGui::CalcTextSize("0").x;
        auto const measurePoint = [&](CaptureCoordinateText const& point) {
            for (auto const& coordinate : point) {
                coordinateWidth = std::max(
                    coordinateWidth,
                    ImGui::CalcTextSize(coordinate.data()).x
                );
            }
        };
        measurePoint(gCaptureInputState.first);
        measurePoint(gCaptureInputState.second);
        coordinateWidth += ImGui::GetStyle().FramePadding.x * 2.0f;
        auto const axisWidth = ImGui::CalcTextSize("X").x;
        auto const spacing = ImGui::GetStyle().ItemSpacing.x;
        auto const buttonWidth = metrics.compact
            ? 0.0f
            : ImGui::CalcTextSize(i18n::tr(i18n::TextKey::ButtonUsePlayerPosition)).x
                + ImGui::GetStyle().FramePadding.x * 2.0f;
        auto const maximumWidth = std::max(
            0.0f,
            (ImGui::GetContentRegionAvail().x - axisWidth * 3.0f - buttonWidth
                - spacing * (metrics.compact ? 5.0f : 6.0f)) / 3.0f
        );
        coordinateWidth = std::min(coordinateWidth, maximumWidth);
        ImGui::BeginDisabled(!model.captureWorldAvailable);
        auto const firstValid = renderCapturePoint(
            "First", i18n::TextKey::LabelCapturePoint1, model.capture.first, CapturePointId::First,
            gCaptureInputState.first, coordinateWidth, actions, metrics
        );
        ImGui::Spacing();
        auto const secondValid = renderCapturePoint(
            "Second", i18n::TextKey::LabelCapturePoint2, model.capture.second, CapturePointId::Second,
            gCaptureInputState.second, coordinateWidth, actions, metrics
        );
        ImGui::EndDisabled();

        if (firstValid && secondValid) {
            auto const sizeX = static_cast<std::uint64_t>(std::abs(
                static_cast<std::int64_t>(model.capture.second.x) - model.capture.first.x
            )) + 1;
            auto const sizeY = static_cast<std::uint64_t>(std::abs(
                static_cast<std::int64_t>(model.capture.second.y) - model.capture.first.y
            )) + 1;
            auto const sizeZ = static_cast<std::uint64_t>(std::abs(
                static_cast<std::int64_t>(model.capture.second.z) - model.capture.first.z
            )) + 1;
            using namespace structure::capture;
            Point const first{model.capture.first.x, model.capture.first.y, model.capture.first.z};
            Point const second{model.capture.second.x, model.capture.second.y, model.capture.second.z};
            auto const volume = detail::captureVolume(first, second);
            ImGui::Text(i18n::tr(i18n::TextKey::LabelCaptureSize), sizeX, sizeY, sizeZ);
            if (volume) ImGui::Text(i18n::tr(i18n::TextKey::LabelCaptureVolume), *volume);
            if (!detail::captureBoundsSupported(first, second)) {
                ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::CaptureStatusBoundsInvalid));
            }
        }

        ImGui::Dummy(ImVec2(0.0f, metrics.gap * 0.55f));
        ImGui::BeginDisabled(!model.captureWorldAvailable);
        renderCheckboxRow(
            "##IncludeEntities",
            i18n::tr(i18n::TextKey::CheckboxIncludeEntities),
            model.capture.includeEntities,
            metrics
        );
        ImGui::EndDisabled();
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonClearSelection)) && actions.clearCapture) {
            actions.clearCapture();
        }
        if (!metrics.compact) ImGui::SameLine();
        ImGui::BeginDisabled(
            !model.captureWorldAvailable || !firstValid || !secondValid
        );
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonExportMcstructure)) && actions.exportCapture) {
            actions.exportCapture(model.capture);
        }
        ImGui::EndDisabled();
    });
    ImGui::TextDisabled("%s",i18n::tr(i18n::TextKey::HintCaptureClientOnly));
    ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::HintCaptureHowTo));
}

namespace {

bool renderExperimentalInfoButton(char const* label) {
    auto const& style = ImGui::GetStyle();
    auto const  textSize = ImGui::CalcTextSize(label);
    auto const  buttonSize = ImVec2(
        textSize.x + style.FramePadding.x * 2.0f,
        textSize.y + style.FramePadding.y * 2.0f
    );

    // The CJK atlas' visible glyphs sit slightly below the centre of ImGui's
    // logical line box. Draw the label ourselves with a scale-aware optical
    // correction while retaining the normal Button hit box and interaction.
    bool const pressed = ImGui::Button("##ExperimentalInfo", buttonSize);
    auto const minimum = ImGui::GetItemRectMin();
    auto const maximum = ImGui::GetItemRectMax();
    auto const opticalOffset = ImGui::GetFontSize() * 0.07f;
    ImGui::GetWindowDrawList()->AddText(
        ImVec2(
            minimum.x + (maximum.x - minimum.x - textSize.x) * 0.5f,
            minimum.y + (maximum.y - minimum.y - textSize.y) * 0.5f - opticalOffset
        ),
        ImGui::GetColorU32(ImGuiCol_Text),
        label
    );
    return pressed;
}

// The experimental-features consent modal. On "启用" it records consent and
// enables the client-only material grab the user was trying to turn on
// (pendingFeature: 4 client-only grab; -1 view-only, 0 none). The three normal
// assisted-placement routes no longer ask for consent; their authorization and
// placement-safety checks remain in the executor.
void renderExperimentalConsentModal(
    MenuModel& model, MenuActions const& actions, int& pendingFeature
) {
    auto const displaySize = ImGui::GetIO().DisplaySize;
    auto const popupWidth = std::min(
        displaySize.x * 0.90f,
        ImGui::GetFontSize() * 26.0f + ImGui::GetStyle().WindowPadding.x * 2.0f
    );
    ImGui::SetNextWindowPos(
        ImVec2(displaySize.x * 0.5f, displaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f)
    );
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(popupWidth, 0.0f),
        ImVec2(popupWidth, std::numeric_limits<float>::max())
    );
    if (!ImGui::BeginPopupModal(
            "##ExperimentalConsent", nullptr,
            ImGuiWindowFlags_AlwaysAutoResize
                | ImGuiWindowFlags_NoSavedSettings
                | ImGuiWindowFlags_NoScrollbar
        )) {
        return;
    }
    ImGui::TextUnformatted(i18n::tr(i18n::TextKey::ModalTitleExperimental));
    ImGui::Separator();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
    ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::ExperimentalWarningIntro));
    ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::ExperimentalWarningAntiCheat));
    ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::ExperimentalWarningAllowed));
    ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::ExperimentalWarningConsequence));
    ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::ExperimentalWarningResponsibility));
    ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::ExperimentalWarningManualSafe));
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    // The notice is also reachable as plain information. In that view there is
    // nothing to enable, so only a close action is offered instead of a
    // misleading no-op "enable" button. The enable/cancel pair is reserved for
    // the client-only material grab, which still requires explicit consent.
    if (model.experimentalConsent || pendingFeature <= 0) {
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonClose))) {
            pendingFeature = 0;
            ImGui::CloseCurrentPopup();
        }
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.20f, 0.22f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.26f, 0.28f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.62f, 0.16f, 0.18f, 1.0f));
        bool const enable = ImGui::Button(i18n::tr(i18n::TextKey::ButtonConsentEnable));
        ImGui::PopStyleColor(3);
        if (enable) {
            if (actions.giveExperimentalConsent) actions.giveExperimentalConsent();
            model.experimentalConsent = true;
            if(pendingFeature==4) {
                model.clientOnlyGrabEnabled=true;
            }
            pendingFeature = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonCancel))) {
            pendingFeature = 0;
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

} // namespace

void renderPlacementModeSelector(MenuModel& model, UiMetrics const& metrics) {
    int mode=model.manualPlace?1:model.easyPlaceMultiEnabled?3:model.easyPlaceEnabled?2:model.rangeEnabled?4:0;
    char const* labels[]{"OFF",i18n::tr(i18n::TextKey::ModeManual),i18n::tr(i18n::TextKey::ModeEasy),i18n::tr(i18n::TextKey::ModeEasyMulti),i18n::tr(i18n::TextKey::ModeRange)};
    ImGui::SetNextItemWidth(-1.f);
    if(ImGui::Combo("##BuildMode",&mode,labels,5)){
        model.manualPlace=mode==1;model.easyPlaceEnabled=mode==2;
        model.easyPlaceMultiEnabled=mode==3;model.rangeEnabled=mode==4;
    }
        if (model.manualPlace || model.easyPlaceEnabled
            || model.easyPlaceMultiEnabled || model.rangeEnabled) {
            char const* mode = model.manualPlace
                ? i18n::tr(i18n::TextKey::ModeManual)
                : model.easyPlaceMultiEnabled
                    ? i18n::tr(i18n::TextKey::ModeEasyMulti)
                    : model.easyPlaceEnabled
                        ? i18n::tr(i18n::TextKey::ModeEasy)
                        : i18n::tr(i18n::TextKey::ModeRange);
            ImGui::TextWrapped(i18n::tr(i18n::TextKey::HintModeEnabled), mode);
            if (!model.hasLoadedStructure) {
                ImGui::TextDisabled(
                    "%s", i18n::tr(i18n::TextKey::HintModeUnavailableNoStructure)
                );
            } else if (!model.placementRuntimeReady) {
                ImGui::TextDisabled(
                    "%s", i18n::tr(i18n::TextKey::HintModeUnavailableRuntime)
                );
            }
        } else {
            ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HintAssistedDisabled));
        }
    // The execution keys are still edited only on the Hotkeys page.
}

void renderExperimentalPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics, bool includeMode) {
    static int pendingConsentFeature = 0;
    renderSection(
        "##AssistedPlacement", i18n::tr(i18n::TextKey::SectionAssistedPlacement), metrics, [&] {
        // The说明 / consent entry sits at the very top and is coloured to stand out.
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.20f, 0.22f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.26f, 0.28f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.62f, 0.16f, 0.18f, 1.0f));
            char const* label = model.experimentalConsent
                ? i18n::tr(i18n::TextKey::ButtonExperimentalInfoView)
                : i18n::tr(i18n::TextKey::ButtonExperimentalInfoOpen);
            if (renderExperimentalInfoButton(label)) {
                pendingConsentFeature = -1;
                ImGui::OpenPopup("##ExperimentalConsent");
            }
            ImGui::PopStyleColor(3);
        }
        renderExperimentalConsentModal(model, actions, pendingConsentFeature);
        ImGui::Dummy(ImVec2(0.0f, metrics.gap * 0.25f));

        auto const gate = [&](bool& flag, int feature) {
            if (flag && !model.experimentalConsent) {
                flag = false;
                pendingConsentFeature = feature;
                ImGui::OpenPopup("##ExperimentalConsent");
            }
        };
        if(includeMode)renderPlacementModeSelector(model,metrics);
        ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::ProtectedSlots));
        for (int i=0;i<9;++i) {
            if (i%5) ImGui::SameLine();
            bool locked=(model.protectedSlots&(1<<i))!=0;
            char const label[]{static_cast<char>('1'+i),0};
            ImGui::PushID(i);
            if (ImGui::Checkbox(label,&locked)) model.protectedSlots^=1<<i;
            ImGui::PopID();
        }
        renderCheckboxRow("##FailureHud",i18n::tr(i18n::TextKey::FailureHud),model.failureHud,metrics);
        if (!model.legacyFastPlacement) {
            ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::HintEasyPlaceMulti));
            if (model.easyPlaceMultiEnabled) {
                renderSteppedInt("FastRestriction", i18n::tr(i18n::TextKey::LabelFastRestriction),
                    model.fastRestriction, 0, 3, metrics);
                renderCheckboxRow("##FastRetain", i18n::tr(i18n::TextKey::CheckboxFastRetain),
                    model.fastRetain, metrics);
                renderCheckboxRow("##RestoreHand",i18n::tr(i18n::TextKey::RestoreHand),model.restoreHand,metrics);
            }
            if (model.easyPlaceMultiEnabled)
                ImGui::TextWrapped("%s  [%s]",i18n::tr(i18n::TextKey::HintFastStop),
                    place::fast::reasons[static_cast<unsigned>(place::fast::lastStop.load())]);
        }
        ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::HintCreativePickBlock));
        ImGui::Dummy(ImVec2(0.0f, metrics.gap * 0.5f));
        renderCheckboxRow(
            "##ClientOnlyGrab",
            i18n::tr(i18n::TextKey::CheckboxClientOnlyGrab),
            model.clientOnlyGrabEnabled,
            metrics
        );
        gate(model.clientOnlyGrabEnabled, 4);
        ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::HintClientOnlyGrab));
        // The right-click modifier chord is edited on the Hotkeys page; the
        // consent gate above stays here because it guards item acquisition.
        ImGui::TextDisabled("%s: %s",
            i18n::tr(i18n::TextKey::SectionGrabMaterials),
            grabGestureDisplay(model.clientOnlyGrabModifiers).c_str());
        ImGui::Dummy(ImVec2(0.0f, metrics.gap * 0.25f));
        if (model.legacyFastPlacement) {
        ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HintEasyPlaceMultiSettings));
        ImGui::BeginDisabled(!model.easyPlaceMultiEnabled);
        renderSteppedInt(
            "EasyPlaceMaxPerTick",
            i18n::tr(i18n::TextKey::LabelEasyPlaceMaxPerTick),
            model.easyPlaceMaxPerTick,
            1,
            4,
            metrics
        );
        ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::HintEasyPlaceMaxPerTick));
        renderSteppedInt(
            "EasyPlaceColumnDepth",
            i18n::tr(i18n::TextKey::LabelEasyPlaceColumnDepth),
            model.easyPlaceColumnDepth,
            1,
            4,
            metrics
        );
        ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::HintEasyPlaceColumnDepth));
        ImGui::EndDisabled();
        }
        renderSteppedInt(
            "PlacementRadius",
            i18n::tr(i18n::TextKey::LabelPlacementRadius),
            model.placementRadius,
            1,
            4,
            metrics
        );
        renderSteppedInt(
            "AutoPlacementBreakCooldown",
            i18n::tr(i18n::TextKey::LabelAutoPlacementCooldown),
            model.autoPlacementBreakCooldownSeconds,
            0,
            60,
            metrics
        );
        // EP-02: the real dispatch/acceptance counters, not just the periodic
        // log line. Reading them is non-destructive, so opening this page does
        // not hide the next log interval. "Sent" is a packet submission, never
        // a server acknowledgement; the native true/false pair is the return
        // value of the native build call.
        if (model.easyPlaceStatsAvailable) {
            ImGui::Separator();
            ImGui::TextUnformatted(i18n::tr(i18n::TextKey::SectionEasyPlaceStats));
            ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HintEasyPlaceStats));
            ImGui::TextWrapped(i18n::tr(i18n::TextKey::LabelEasyPlaceStatsCounts),
                static_cast<unsigned long long>(model.easyPlaceTicks),
                static_cast<unsigned long long>(model.easyPlaceSent),
                static_cast<unsigned long long>(model.easyPlaceNativeTrue),
                static_cast<unsigned long long>(model.easyPlaceNativeFalse),
                static_cast<unsigned long long>(model.easyPlaceRejected),
                static_cast<unsigned long long>(model.easyPlaceNoTarget),
                static_cast<unsigned long long>(model.easyPlaceNoMaterial),
                static_cast<unsigned long long>(model.easyPlacePlanRejected),
                static_cast<unsigned long long>(model.easyPlaceSuppressed),
                static_cast<unsigned long long>(model.easyPlaceStairDrift),
                static_cast<unsigned long long>(model.easyPlaceSwapBlocked));
            ImGui::TextWrapped(i18n::tr(i18n::TextKey::LabelEasyPlaceStatsTiming),
                static_cast<unsigned long long>(model.easyPlaceTickAvgUs),
                static_cast<unsigned long long>(model.easyPlaceTickMaxUs),
                static_cast<unsigned long long>(model.easyPlaceRayAvgUs),
                static_cast<unsigned long long>(model.easyPlaceRayMaxUs),
                static_cast<unsigned long long>(model.easyPlacePlanAvgUs),
                static_cast<unsigned long long>(model.easyPlacePlanMaxUs));
        }
    });
}

void renderTransformPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics,
    bool includeHotkeys) {
    renderSection("##Transform", i18n::tr(i18n::TextKey::SectionTransform), metrics, [&] {
    ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::HintTransformHowTo));
        static char const* rotationNames[]{"0°", "90°", "180°", "270°"};
        char const* mirrorNames[]{
            i18n::tr(i18n::TextKey::ComboMirrorNone), "X", "Z"
        };
        auto const transformComboWidth = std::max(
            adaptiveComboWidth(rotationNames, 4),
            adaptiveComboWidth(mirrorNames, 3)
        );
        renderValueRow(i18n::tr(i18n::TextKey::LabelRotation), metrics, [&] {
            ImGui::SetNextItemWidth(transformComboWidth);
            ImGui::Combo("##Rotation", &model.rotation, rotationNames, 4);
        });
        renderValueRow(i18n::tr(i18n::TextKey::LabelMirror), metrics, [&] {
            ImGui::SetNextItemWidth(transformComboWidth);
            ImGui::Combo("##Mirror", &model.mirror, mirrorNames, 3);
        });
        ImGui::Separator();
        renderSteppedInt("OffsetX", i18n::tr(i18n::TextKey::LabelOffsetX), model.offsetX, std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), metrics);
        renderSteppedInt("OffsetY", i18n::tr(i18n::TextKey::LabelOffsetY), model.offsetY, std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), metrics);
        renderSteppedInt("OffsetZ", i18n::tr(i18n::TextKey::LabelOffsetZ), model.offsetZ, std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), metrics);
        if (includeHotkeys) {
            ImGui::Separator();
            renderHotkeySummary(model, HotkeyId::MoveLeft);
            renderHotkeySummary(model, HotkeyId::MoveRight);
            renderHotkeySummary(model, HotkeyId::MoveForward);
            renderHotkeySummary(model, HotkeyId::MoveBackward);
            renderHotkeySummary(model, HotkeyId::MoveUp);
            renderHotkeySummary(model, HotkeyId::MoveDown);
        }
    });
}

void renderRenderPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    renderSection(
        "##LayerSettings", i18n::tr(i18n::TextKey::SectionLayerSettings), metrics, [&] {
        char const* axisNames[]{
            i18n::tr(i18n::TextKey::ComboLayerAxisY),
            i18n::tr(i18n::TextKey::ComboLayerAxisX),
            i18n::tr(i18n::TextKey::ComboLayerAxisMaterial),
            i18n::tr(i18n::TextKey::LayerBottomToTop), i18n::tr(i18n::TextKey::LayerTopToBottom), i18n::tr(i18n::TextKey::LayerWestToEast), i18n::tr(i18n::TextKey::LayerEastToWest), i18n::tr(i18n::TextKey::LayerNorthToSouth), i18n::tr(i18n::TextKey::LayerSouthToNorth)
        };
        char const* layerModeNames[]{
            i18n::tr(i18n::TextKey::ComboRangeAll),
            i18n::tr(i18n::TextKey::ComboRangeSingle),
            i18n::tr(i18n::TextKey::ComboRangeUpToCurrent),
            i18n::tr(i18n::TextKey::ComboRangeFromCurrent)
        };
        char const* materialModeNames[]{
            i18n::tr(i18n::TextKey::ComboMaterialAll),
            i18n::tr(i18n::TextKey::ComboMaterialSingle),
            i18n::tr(i18n::TextKey::ComboMaterialUpToCurrent),
            i18n::tr(i18n::TextKey::ComboMaterialFromCurrent)
        };
        renderValueRow(i18n::tr(i18n::TextKey::LabelLayerAxis), metrics, [&] {
            ImGui::SetNextItemWidth(adaptiveComboWidth(axisNames, 9));
            if (ImGui::Combo("##LayerAxis", &model.layerAxis, axisNames, 9)) {
                model.displayLayer = std::clamp(model.displayLayer, 0, maxLayer(model));
            }
        });
        renderValueRow(i18n::tr(i18n::TextKey::LabelDisplayRange), metrics, [&] {
            auto const modeNames = structure::layerAxisFromInt(model.layerAxis)
                    == structure::LayerAxis::Material
                ? materialModeNames : layerModeNames;
            ImGui::SetNextItemWidth(adaptiveComboWidth(modeNames, 4));
            ImGui::Combo("##LayerMode", &model.layerDisplayMode, modeNames, 4);
        });
        if (structure::layerAxisFromInt(model.layerAxis) == structure::LayerAxis::Material) {
            auto materialNumber = model.displayLayer + 1;
            renderSteppedInt(
                "DisplayMaterial", i18n::tr(i18n::TextKey::LabelCurrentMaterial), materialNumber,
                1, maxLayer(model) + 1, metrics
            );
            model.displayLayer = materialNumber - 1;
        } else {
            renderSteppedInt(
                "DisplayLayer", i18n::tr(i18n::TextKey::LabelCurrentLayer), model.displayLayer,
                0, maxLayer(model), metrics
            );
        }
        if (!metrics.compact) ImGui::SameLine(0.0f, metrics.gap * 0.55f);
        ImGui::PushTextWrapPos(-1.0f);
        if (structure::layerAxisFromInt(model.layerAxis) == structure::LayerAxis::Material) {
            ImGui::TextDisabled(
                i18n::tr(i18n::TextKey::HintMaterialOrder), maxLayer(model) + 1
            );
        } else {
            ImGui::TextDisabled(
                i18n::tr(i18n::TextKey::HintLayerZeroBased),
                maxLayer(model),
                layerAxisDisplayName(model.layerAxis)
            );
        }
        ImGui::PopTextWrapPos();
        ImGui::Separator();
        renderHotkeySummary(model, HotkeyId::LayerIncrease);
        renderCheckboxRow("##AutoLayer",i18n::tr(i18n::TextKey::AutoLayer),model.autoLayer,metrics);
        ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::AutoLayerHint));
        renderHotkeySummary(model, HotkeyId::LayerDecrease);
    });

    renderSection(
        "##ProjectionStyle", i18n::tr(i18n::TextKey::SectionProjectionStyle), metrics, [&] {
        auto opacity = static_cast<int>(std::lround(model.opacity * 100.0f));
        renderValueRow(i18n::tr(i18n::TextKey::LabelOpacity),metrics,[&]{
            if(ImGui::SliderInt("##OpacitySlider",&opacity,0,100,"%d%%"))model.opacity=static_cast<float>(opacity)/100.f;
        });
        renderNumericValueRow(i18n::tr(i18n::TextKey::LabelOpacity), metrics, [&] {
            if (ImGui::InputInt("##Opacity", &opacity, 0, 0)) {
                model.opacity = static_cast<float>(std::clamp(opacity, 0, 100)) / 100.0f;
            }
        });
        renderCheckboxRow(
            "##RenderBounds",
            i18n::tr(i18n::TextKey::CheckboxRenderBounds),
            model.structureBoundsEnabled,
            metrics
        );
        ImGui::BeginDisabled(!model.structureBoundsEnabled);
        renderCheckboxRow(
            "##RegionBorders",
            "リージョンごとの境界線を表示（黄）",
            model.regionBoundsEnabled,
            metrics
        );
        ImGui::EndDisabled();
    });

    renderSection(
        "##CorrectionStyle", i18n::tr(i18n::TextKey::SectionCorrectionStyle), metrics, [&] {
        using namespace projection::detail;
        model.comparisonStrength = normalizeComparisonStrength(model.comparisonStrength);
        model.correctionOutlineWidth = normalizeCorrectionOutlineWidth(model.correctionOutlineWidth);
        auto strength = static_cast<int>(std::lround(model.comparisonStrength * 100.0f));
        renderValueRow(i18n::tr(i18n::TextKey::LabelComparisonStrength), metrics, [&] {
            if (ImGui::SliderInt("##ComparisonStrengthSlider", &strength, 0, 200, "%d%%")) {
                model.comparisonStrength = static_cast<float>(strength) / 100.0f;
            }
        });
        renderNumericValueRow(i18n::tr(i18n::TextKey::LabelComparisonStrength), metrics, [&] {
            if (ImGui::InputInt("##ComparisonStrengthValue", &strength, 0, 0)) {
                model.comparisonStrength = static_cast<float>(std::clamp(strength, 0, 200)) / 100.0f;
            }
        });
        ImGui::PushID("ComparisonStrength");
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonResetComparisonStrength))) {
            model.comparisonStrength = DefaultComparisonStrength;
        }
        ImGui::PopID();
        renderValueRow(i18n::tr(i18n::TextKey::LabelCorrectionOutlineWidth), metrics, [&] {
            ImGui::SliderFloat("##CorrectionOutlineWidthSlider", &model.correctionOutlineWidth, 1.0f, 8.0f, "%.1f");
        });
        renderNumericValueRow(i18n::tr(i18n::TextKey::LabelCorrectionOutlineWidth), metrics, [&] {
            if (ImGui::InputFloat("##CorrectionOutlineWidthValue", &model.correctionOutlineWidth, 0.0f, 0.0f, "%.1f")) {
                model.correctionOutlineWidth = normalizeCorrectionOutlineWidth(model.correctionOutlineWidth);
            }
        });
        ImGui::PushID("CorrectionOutlineWidth");
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonResetCorrectionOutlineWidth))) {
            model.correctionOutlineWidth = DefaultCorrectionOutlineWidth;
        }
        ImGui::PopID();
        ImGui::PushTextWrapPos(-1.0f);
        ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HintCorrectionOutlineWidth));
        ImGui::PopTextWrapPos();
        auto fill = static_cast<int>(std::lround(model.correctionFillOpacity * 100.0f));
        renderNumericValueRow(i18n::tr(i18n::TextKey::LabelCorrectionFill), metrics, [&] {
            if (ImGui::InputInt("##CorrectionFill", &fill, 0, 0)) {
                model.correctionFillOpacity = static_cast<float>(std::clamp(fill, 0, 100)) / 100.0f;
            }
        });
        auto outline = static_cast<int>(std::lround(model.correctionOutlineOpacity * 100.0f));
        renderNumericValueRow(i18n::tr(i18n::TextKey::LabelCorrectionOutline), metrics, [&] {
            if (ImGui::InputInt("##CorrectionOutline", &outline, 0, 0)) {
                model.correctionOutlineOpacity = static_cast<float>(std::clamp(outline, 0, 100)) / 100.0f;
            }
        });
        if (ImGui::Button(i18n::tr(i18n::TextKey::ButtonResetCorrectionStyle))) {
            if (actions.resetCorrectionStyle) actions.resetCorrectionStyle();
            model.correctionFillOpacity = 0.15f;
            model.correctionOutlineOpacity = 1.0f;
            model.comparisonStrength = DefaultComparisonStrength;
            model.correctionOutlineWidth = DefaultCorrectionOutlineWidth;
        }
    });

    renderSection("##SeeThrough", i18n::tr(i18n::TextKey::SectionSeeThrough), metrics, [&] {
        renderCheckboxRow(
            "##CorrectionSeeThrough",
            i18n::tr(i18n::TextKey::CheckboxCorrectionSeeThrough),
            model.correctionSeeThrough,
            metrics
        );
        renderCheckboxRow(
            "##MissingSeeThrough",
            i18n::tr(i18n::TextKey::CheckboxMissingSeeThrough),
            model.missingSeeThrough,
            metrics
        );
    });

    // Closing advice for the whole page: Vibrant Visuals changes the render
    // path this mod hooks, so it is worth saying once, at the end, rather than
    // hanging it off any single control above.
    ImGui::Dummy(ImVec2(0.0f, metrics.gap * 0.4f));
    ImGui::PushTextWrapPos(-1.0f);
    ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HintVibrantVisuals));
    ImGui::PopTextWrapPos();
}

void renderHotkeysPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    renderSection("##Hotkeys", i18n::tr(i18n::TextKey::SectionHotkeys), metrics, [&] {
    ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::HintHotkeysHowTo));
        auto maxLabelWidth = 0.0f;
        auto maxBindingWidth = ImGui::CalcTextSize(i18n::tr(i18n::TextKey::HintPressKeys)).x;
        for (auto const& hotkey : model.hotkeys) {
            maxLabelWidth = std::max(maxLabelWidth, ImGui::CalcTextSize(hotkey.label.c_str()).x);
            maxBindingWidth = std::max(maxBindingWidth, ImGui::CalcTextSize(hotkey.display.c_str()).x);
        }
        auto const bindingPadding = ImGui::GetStyle().FramePadding.x * 2.0f;
        auto const preferredBindingWidth = maxBindingWidth + bindingPadding;
        auto const rowSpacing = metrics.gap * 0.70f;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, rowSpacing));
        for (auto const& hotkey : model.hotkeys) {
            ImGui::PushID(static_cast<int>(hotkey.id));
            auto const rowStart = ImGui::GetCursorPosX();
            if (metrics.compact || ImGui::GetContentRegionAvail().x < maxLabelWidth+preferredBindingWidth+metrics.gap*16.f) {
                ImGui::TextWrapped("%s",hotkey.label.c_str());
            } else {
                // Put the action first: scanning the left edge now explains
                // what a shortcut does before showing its current binding.
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(hotkey.label.c_str());
                ImGui::SameLine();
                // Reserve one label column for every row.  Binding fields no
                // longer shift horizontally with the length of their action.
                auto const controlX = rowStart + maxLabelWidth + metrics.gap * 1.4f;
                ImGui::SetCursorPosX(controlX);
            }
            renderHotkeyControls(hotkey, actions, preferredBindingWidth);
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
        if(!model.directMenuRoutesReady)ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::HotkeyRouteUnavailable));
        ImGui::Separator();
        radialEditor(model.radialActions);
        // Wheel-triggered and mouse-triggered gestures are not HotkeyId slots,
        // so their modifier chords are listed here with the key bindings. They
        // use the same model fields the controller persists; the feature pages
        // keep only their switches and consent gates.
        renderProjectionOffsetGesture(model, metrics);
        renderMaterialGrabGesture(model);
        ImGui::Separator();
        // "Reset all" restores the gesture defaults too. Mirror the reset result
        // into this frame's model so the apply pass cannot write the pre-reset
        // values back.
        auto const resetTitle=i18n::tr(i18n::TextKey::ButtonResetAllHotkeys);
        auto const resetPopup=std::string(resetTitle)+"###LHoloResetAllHotkeys";
        if(ImGui::Button(resetTitle)&&actions.resetHotkeys)ImGui::OpenPopup(resetPopup.c_str());
        if(ImGui::BeginPopupModal(resetPopup.c_str(),nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
            ImGui::TextWrapped("%s",resetTitle);
            if(ImGui::Button(i18n::tr(i18n::TextKey::ButtonCancel)))ImGui::CloseCurrentPopup();
            if(ImGui::GetContentRegionAvail().x>ImGui::CalcTextSize(resetTitle).x+metrics.gap*4.f)ImGui::SameLine();
            if(ImGui::Button(resetTitle)&&actions.resetHotkeys){
                actions.resetHotkeys();model.radialActions=input::defaultRadial;model.clientOnlyGrabModifiers=2;
                model.projectionOffsetWheelEnabled=true;model.projectionOffsetModifiers=static_cast<int>(kHotkeyModifierAlt);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::TextDisabled("%s", i18n::tr(i18n::TextKey::HintChatCommand));
    });
}

void renderHudPage(MenuModel& model, UiMetrics const& metrics) {
    renderSection("##Hud", i18n::tr(i18n::TextKey::SectionHud), metrics, [&] {
        renderCheckboxRow(
            "##HudEnabled", i18n::tr(i18n::TextKey::CheckboxHudEnabled), model.hudEnabled, metrics
        );
        ImGui::BeginDisabled(!model.hudEnabled);
        char const* positions[]{
            i18n::tr(i18n::TextKey::CornerTopLeft),
            i18n::tr(i18n::TextKey::CornerBottomLeft),
            i18n::tr(i18n::TextKey::CornerTopRight),
            i18n::tr(i18n::TextKey::CornerBottomRight)
        };
        renderValueRow(i18n::tr(i18n::TextKey::LabelHudPosition), metrics, [&] {
            ImGui::SetNextItemWidth(adaptiveComboWidth(positions, 4));
            ImGui::Combo("##HudPosition", &model.hudPosition, positions, 4);
        });
        renderCheckboxRow(
            "##HudFileName",
            i18n::tr(i18n::TextKey::CheckboxHudFileName),
            model.hudShowFileName,
            metrics
        );
        renderCheckboxRow(
            "##HudLayer",
            i18n::tr(i18n::TextKey::CheckboxHudLayer),
            model.hudShowLayer,
            metrics
        );
        renderCheckboxRow(
            "##HudOverallProgress",
            i18n::tr(i18n::TextKey::CheckboxHudOverallProgress),
            model.hudShowOverallProgress,
            metrics
        );
        renderCheckboxRow(
            "##HudProgress",
            i18n::tr(i18n::TextKey::CheckboxHudProgress),
            model.hudShowProgress,
            metrics
        );
        renderCheckboxRow(
            "##HudProjectedBlockName",
            i18n::tr(i18n::TextKey::CheckboxHudProjectedBlockName),
            model.hudShowProjectedBlockName,
            metrics
        );
        renderCheckboxRow(
            "##HudWrongState",
            i18n::tr(i18n::TextKey::CheckboxHudWrongState),
            model.hudShowWrongState,
            metrics
        );
        renderCheckboxRow(
            "##HudWrongType",
            i18n::tr(i18n::TextKey::CheckboxHudWrongType),
            model.hudShowWrongType,
            metrics
        );
        renderCheckboxRow(
            "##HudExtraBlocks",
            i18n::tr(i18n::TextKey::CheckboxHudExtraBlocks),
            model.hudShowExtraBlocks,
            metrics
        );
        ImGui::EndDisabled();
        ImGui::Separator();
        renderCheckboxRow(
            "##MaterialHudEnabled",
            i18n::tr(i18n::TextKey::CheckboxMaterialHudEnabled),
            model.materialHudEnabled,
            metrics
        );
        ImGui::BeginDisabled(!model.materialHudEnabled);
        renderValueRow(i18n::tr(i18n::TextKey::LabelMaterialHudPosition), metrics, [&] {
            ImGui::SetNextItemWidth(adaptiveComboWidth(positions, 4));
            ImGui::Combo("##MaterialHudPosition", &model.materialHudPosition, positions, 4);
        });
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::HintHudHowTo));
    });
}

void renderInterfacePage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    renderSection(
        "##InterfaceSettings", i18n::tr(i18n::TextKey::SectionInterfaceSettings), metrics, [&] {
        renderSteppedFloat(
            "UiScaleValue", i18n::tr(i18n::TextKey::LabelUiScale), model.uiScale,
            1.0f, 5.0f, 0.1f, metrics
        );
        std::vector<char const*> languageNames;
        auto const availableLanguages = i18n::languages();
        languageNames.reserve(availableLanguages.size());
        for (std::size_t index = 0; index < availableLanguages.size(); ++index) {
            languageNames.push_back(i18n::languageName(index));
        }
        auto const languageCount = static_cast<int>(languageNames.size());
        // Label first, like the stepped row above: this page reads left to
        // right, so the value follows the name instead of preceding it.
        if (metrics.compact) {
            ImGui::TextUnformatted(i18n::tr(i18n::TextKey::LabelLanguage));
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(i18n::tr(i18n::TextKey::LabelLanguage));
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 0.55f);
        }
        if (languageCount > 0) {
            model.language = std::clamp(model.language, 0, languageCount - 1);
            ImGui::SetNextItemWidth(adaptiveComboWidth(languageNames.data(), languageCount));
            // The selection is persisted by applyStructureMenuModel; the next
            // frame then rebuilds every string from the new language.
            ImGui::Combo("##Language", &model.language, languageNames.data(), languageCount);
        }
        ImGui::Separator();
        renderHotkeySummary(model, HotkeyId::Gui);
    });
}

void renderMaterialPopup(MenuModel const& model, UiMetrics const& metrics) {
    auto const popupName = materialPopupName();
    if (!ImGui::IsPopupOpen(popupName.c_str())) return;
    auto const closeLabel=i18n::tr(i18n::TextKey::ButtonClose);
    auto const closeWidth=ImGui::CalcTextSize(closeLabel).x+ImGui::GetStyle().FramePadding.x*2;
    auto const popupSize=ImVec2(std::min(980.f*metrics.scale,metrics.viewport.x*.86f),metrics.viewport.y*.84f);
    ImGui::SetNextWindowSize(popupSize, ImGuiCond_Always);
    if (!ImGui::BeginPopupModal(
            popupName.c_str(),
            nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar
                | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings
        )) return;

    ImGui::TextUnformatted(i18n::tr(i18n::TextKey::MaterialListTitle));
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(
        ImGui::GetCursorPosX(),
        ImGui::GetWindowWidth() - closeWidth - metrics.sectionPadding
    ));
    if (ImGui::Button(closeLabel)) ImGui::CloseCurrentPopup();
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0.0f, metrics.gap * 0.35f));

    renderMaterialBill(model,{},metrics,0,false);
    ImGui::EndPopup();
}

void renderNavigation(MenuModel& model, UiMetrics const& metrics, bool compact) {
    // Display frequent schematic routes together; enum values and widget IDs
    // remain stable for saved state and future direct hotkey routing.
    constexpr std::array navigation{
        MenuPage::Projection,MenuPage::Schematics,MenuPage::Verification,MenuPage::Materials,
        MenuPage::CreateStructure,MenuPage::Render,
        MenuPage::Hud,MenuPage::Hotkeys,MenuPage::Interface};
    static_assert(navigation.size()+2==kMenuPageCount); // Transform and building details live in Placed.
    if (compact) {
        if (ImGui::BeginCombo("##PageNavigation", pageName(model.page))) {
            for (auto const page : navigation) {
                if (ImGui::Selectable(pageName(page), model.page == page)) model.page = page;
            }
            ImGui::EndCombo();
        }
        return;
    }
    for (std::size_t index = 0; index < navigation.size(); ++index) {
        auto const page = navigation[index];
        auto const* name = pageName(page);
        auto selected = model.page == page;
        ImGui::PushID(static_cast<int>(page));
        auto const min = ImGui::GetCursorScreenPos();
        auto const width=std::max(1.f,ImGui::GetContentRegionAvail().x);
        auto const inset=std::min(metrics.sectionPadding*.85f,width*.12f);
        auto const textWidth=std::max(1.f,width-inset*2.f);
        auto const textSize=ImGui::CalcTextSize(name,nullptr,false,textWidth);
        auto const height=std::max(ImGui::GetFrameHeight(),textSize.y+metrics.sectionPadding*.72f);
        auto const size=ImVec2(width,height);
        if(ImGui::InvisibleButton("##NavigationItem",size,ImGuiButtonFlags_EnableNav)){model.page=page;selected=true;}
        auto const max = ImGui::GetItemRectMax();
        auto const hovered = ImGui::IsItemHovered();
        auto* drawList = ImGui::GetWindowDrawList();
        if (selected || hovered) {
            drawList->AddRectFilled(
                min,
                max,
                ImGui::GetColorU32(selected ? ImGuiCol_HeaderActive : ImGuiCol_HeaderHovered),
                metrics.rounding * 0.8f
            );
        }
        if(selected){
            auto const strip=std::min(4.f*metrics.scale,inset*.5f);
            drawList->AddRectFilled({min.x+strip,min.y+height*.2f},{min.x+strip*2.f,max.y-height*.2f},ImGui::GetColorU32(ImGuiCol_CheckMark),strip*.5f);
        }
        drawList->AddText(ImGui::GetFont(),ImGui::GetFontSize(),{min.x+inset,min.y+(height-textSize.y)*.5f},ImGui::GetColorU32(ImGuiCol_Text),name,nullptr,textWidth);
        if(ImGui::IsItemFocused())drawList->AddRect(min,max,ImGui::GetColorU32(ImGuiCol_CheckMark),metrics.rounding*.55f,0,std::max(1.f,metrics.scale));
        ImGui::PopID();
    }


}

} // namespace lholo::ui
