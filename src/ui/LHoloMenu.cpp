// LHolo - Fluent-style menu

#include "ui/LHoloMenu.h"

#include "ui/MenuWidgets.h"

#include "ui/MenuPages.h"
#include "ui/ManualPlacementSettings.h"

#include <algorithm>

namespace lholo::ui {
namespace {
// Use the parent window's storage, not the per-frame MenuModel, for the
// transient hover state. The state is discarded when the menu is reopened.
void renderNavigationContents(MenuModel& model, UiMetrics const& metrics) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
    ImGui::TextUnformatted("LHolo");
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s",i18n::tr(i18n::TextKey::MenuTagline));
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0.0f, metrics.gap * 0.35f));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0.0f, metrics.gap * 0.35f));
    renderNavigation(model, metrics);
}
bool inside(ImVec2 p,ImVec2 a,ImVec2 b) {
    return p.x>=a.x && p.x<b.x && p.y>=a.y && p.y<b.y;
}
void renderTarget(MenuModel const& model) {
    auto const* placement = structure::selectedPlacement(model.schematic.session.document);
    auto const label = std::string{i18n::tr(i18n::TextKey::MenuTarget)} + ": "
        + (placement ? placement->name : i18n::tr(i18n::TextKey::MenuNoTarget));
    auto visible = label;
    auto const width = ImGui::GetContentRegionAvail().x;
    if (ImGui::CalcTextSize(visible.c_str()).x > width) {
        while (!visible.empty() && ImGui::CalcTextSize((visible + "...").c_str()).x > width) {
            auto at = visible.size() - 1;
            while (at && (static_cast<unsigned char>(visible[at]) & 0xC0) == 0x80) --at;
            visible.erase(at);
        }
        visible += "...";
    }
    ImGui::TextDisabled("%s", visible.c_str());
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(label.c_str());
        if (placement) ImGui::TextUnformatted(placement->file.c_str());
        ImGui::EndTooltip();
    }
}
} // namespace

void renderMenu(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    bool open = true;
    auto const display = ImGui::GetIO().DisplaySize;
    auto const margin = std::max(18.0f * metrics.scale, std::min(display.x, display.y) * 0.025f);
    auto const windowSize = ImVec2(
        std::min(std::max(display.x * 0.86f, 720.0f), std::max(320.0f, display.x - margin * 2.0f)),
        std::min(std::max(display.y * 0.84f, 480.0f), std::max(280.0f, display.y - margin * 2.0f))
    );
    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(windowSize, ImGuiCond_Always);
    // Native item thumbnail staging is hidden behind this full opaque panel.
    ImGui::SetNextWindowBgAlpha(1.f);
    if (ImGui::Begin(
            "##LHoloMenu", &open,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize
                | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavFocus
                | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar
        )) {
        auto const available=ImGui::GetContentRegionAvail();
        auto const origin=ImGui::GetCursorScreenPos();
        bool const drawer=display.x>=900.f && available.x>=ImGui::GetFrameHeight()*10.f;
        bool const twoPane=drawer || !metrics.compact || (display.x>=600.f && metrics.scale<=1.5f);
        float navText=0.f;
        for(std::size_t page=0;page<kMenuPageCount;++page)
            navText=std::max(navText,ImGui::CalcTextSize(pageName(static_cast<MenuPage>(page))).x);
        auto const navWidth=std::min(std::max(navText+metrics.outerPadding*2.2f,available.x*.22f),available.x*.36f);
        auto const railWidth=std::max(ImGui::GetFrameHeight()+metrics.gap,32.f*metrics.scale);
        auto const flyoutPos=ImVec2(origin.x+railWidth+metrics.gap,origin.y);
        auto const flyoutEnd=ImVec2(flyoutPos.x+navWidth,origin.y+available.y);
        auto* storage=ImGui::GetStateStorage();
        auto const stateId=ImGui::GetID("##NavigationDrawerOpen");
        auto const pinId=ImGui::GetID("##NavigationDrawerPinned");
        auto const delayId=ImGui::GetID("##NavigationDrawerDelay");
        auto const frameId=ImGui::GetID("##NavigationDrawerFrame");
        auto const suppressId=ImGui::GetID("##NavigationDrawerSuppress");
        auto const frame=ImGui::GetFrameCount();
        if(storage->GetInt(frameId,-100)!=frame-1 || !drawer){
            storage->SetBool(stateId,false);storage->SetBool(pinId,false);
            storage->SetFloat(delayId,0.f);storage->SetBool(suppressId,false);
        }
        storage->SetInt(frameId,frame);
        bool expanded=storage->GetBool(stateId);
        bool pinned=storage->GetBool(pinId);
        bool suppressed=storage->GetBool(suppressId);
        auto delay=storage->GetFloat(delayId);
        if(drawer){
            auto const mouse=ImGui::GetIO().MousePos;
            auto const rootPos=ImGui::GetWindowPos();
            auto const trigger=inside(mouse,{rootPos.x,rootPos.y},{flyoutPos.x,origin.y+available.y});
            auto const overFlyout=expanded && inside(mouse,flyoutPos,flyoutEnd);
            bool const over=trigger || overFlyout;
            bool const popup=ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel);
            bool const mouseDown=ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right)
                || ImGui::IsMouseDown(ImGuiMouseButton_Middle);
            if(!over)suppressed=false;
            if(pinned){expanded=true;delay=0.f;}
            else if(popup){expanded=false;delay=0.f;}
            else if(expanded){
                if(over || mouseDown)delay=0.f;
                else if((delay+=ImGui::GetIO().DeltaTime)>=.18f){expanded=false;delay=0.f;}
            }else if(trigger && !suppressed && !mouseDown && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)){
                if((delay+=ImGui::GetIO().DeltaTime)>=.10f){expanded=true;delay=0.f;}
            }else delay=0.f;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(metrics.gap*.3f,metrics.gap*.5f));
            if(ImGui::BeginChild("##NavigationRail",{railWidth,0.f},ImGuiChildFlags_Borders,
                ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar)){
                auto const width=std::max(1.f,ImGui::GetContentRegionAvail().x);
                if(ImGui::Button("##NavigationToggle",{width,ImGui::GetFrameHeight()})){
                    if(pinned){pinned=false;expanded=false;suppressed=true;}
                    else {pinned=true;expanded=true;suppressed=false;}
                    delay=0.f;
                }
                // Draw a hamburger glyph without depending on an icon font.
                auto const lo=ImGui::GetItemRectMin(),hi=ImGui::GetItemRectMax();
                auto const cx=(lo.x+hi.x)*.5f,cy=(lo.y+hi.y)*.5f;
                auto const size=std::min(width*.25f,ImGui::GetFontSize()*.43f);
                auto* draw=ImGui::GetWindowDrawList();
                auto const color=ImGui::GetColorU32(pinned?ImGuiCol_CheckMark:ImGuiCol_Text);
                for(int line=-1;line<=1;++line)draw->AddLine({cx-size,cy+line*size*.6f},{cx+size,cy+line*size*.6f},color,std::max(1.f,metrics.scale));
                if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",i18n::tr(i18n::TextKey::MenuNavigationDrawer));
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::SameLine(0.f,metrics.gap);
        }else if(twoPane){
            if(ImGui::BeginChild("##Navigation",{navWidth,0.f},ImGuiChildFlags_Borders,ImGuiWindowFlags_NoSavedSettings))
                renderNavigationContents(model,metrics);
            ImGui::EndChild();
            ImGui::SameLine(0.f,metrics.gap);
        }
        if (ImGui::BeginChild(
                "##MainPanel", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings
            )) {
            auto const closeLabel = i18n::tr(metrics.compact ? i18n::TextKey::ButtonClose : i18n::TextKey::MenuClose);
            auto const closeWidth = ImGui::CalcTextSize(closeLabel).x
                + ImGui::GetStyle().FramePadding.x * 2.0f;
            bool const headerFits=!twoPane||ImGui::GetContentRegionAvail().x>=ImGui::CalcTextSize(pageName(model.page)).x+closeWidth+metrics.gap;
            if (!twoPane) {
                ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - closeWidth - metrics.gap));
                renderNavigation(model, metrics, true);
            } else {
                ImGui::AlignTextToFramePadding();
                ImGui::TextWrapped("%s",pageName(model.page));
            }
            if(headerFits)ImGui::SameLine();
            ImGui::SetCursorPosX(std::max(
                ImGui::GetCursorPosX(),
                ImGui::GetWindowContentRegionMax().x - closeWidth
            ));
            if (ImGui::Button(closeLabel)) open = false;
            renderTarget(model);
            ImGui::Separator();
            ImGui::Dummy(ImVec2(0.0f, metrics.gap * 0.25f));

            bool renderBody = true;
            if (model.page == MenuPage::Verification) {
                if (ImGui::BeginChild("##VerificationToolbar", ImVec2(0, 0),
                    ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysAutoResize,
                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                    renderBody = renderVerificationToolbar(model, actions, metrics);
                }
                ImGui::EndChild();
            }
            ImGui::PushID(static_cast<int>(model.page));
            if (ImGui::BeginChild(
                    "##PageScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoSavedSettings
                )) {
                switch (model.page) {
                case MenuPage::Projection: renderProjectionPage(model, actions, metrics); break;
                case MenuPage::Schematics: renderSchematicsPage(model, actions, metrics); break;
                case MenuPage::Verification:
                    if (renderBody) renderVerificationPage(model, actions, metrics, false);
                    break;
                case MenuPage::Materials: renderMaterialsPage(model, actions, metrics); break;
                case MenuPage::CreateStructure: renderCreateStructurePage(model, actions, metrics); break;
                case MenuPage::Experimental:
                    renderExperimentalPage(model, actions, metrics);
                    renderManualPlacementSettings(model, metrics);
                    break;
                case MenuPage::Transform: renderTransformPage(model, actions, metrics); break;
                case MenuPage::Render: renderRenderPage(model, actions, metrics); break;
                case MenuPage::Hotkeys: renderHotkeysPage(model, actions, metrics); break;
                case MenuPage::Hud: renderHudPage(model, metrics); break;
                case MenuPage::Interface: renderInterfacePage(model, actions, metrics); break;
                case MenuPage::Count: break;
                }
                if (model.materialPopupRequested) {
                    auto const popupName = materialPopupName();
                    ImGui::OpenPopup(popupName.c_str());
                }
                // Both opening and rendering happen in this page child. Dear
                // ImGui popup IDs are scoped to the current window.
                renderMaterialPopup(model, metrics);
                if(model.directMenuRoute!=input::MenuRoute::None)ImGui::SetScrollY(0);
            }
            ImGui::EndChild();
            ImGui::PopID();
        }
        ImGui::EndChild();
        if(drawer && expanded){
            ImGui::SetCursorScreenPos(flyoutPos);
            auto background=ImGui::GetStyleColorVec4(ImGuiCol_ChildBg);background.w=1.f;
            ImGui::PushStyleColor(ImGuiCol_ChildBg,background);
            auto const before=model.page;
            if(ImGui::BeginChild("##Navigation",{navWidth,available.y},ImGuiChildFlags_Borders,
                ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoFocusOnAppearing)){
                renderNavigationContents(model,metrics);
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
            if(model.page!=before && !pinned){
                expanded=false;suppressed=true;delay=0.f;
            }
        }
        storage->SetBool(stateId,expanded);storage->SetBool(pinId,pinned);
        storage->SetBool(suppressId,suppressed);storage->SetFloat(delayId,delay);
    }
    ImGui::End();
    if (!open) model.closeRequested = true;
    model.directMenuRoute=input::MenuRoute::None;
}

} // namespace lholo::ui
