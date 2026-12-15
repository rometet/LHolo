#include "ui/MaterialsPage.h"
#include "ui/MenuPages.h"
#include "ui/MenuWidgets.h"
#include <array>
#include <cstdio>
#include <ctime>

namespace lholo::ui {
namespace {
using namespace structure::detail;
using i18n::TextKey;
char const* textFor(TextKey key) {return i18n::tr(key);}
void nextIfFits(char const* label,UiMetrics const& metrics,bool radio=false) {
    auto const width=ImGui::CalcTextSize(label).x+(radio ? ImGui::GetFrameHeight()+ImGui::GetStyle().ItemInnerSpacing.x : ImGui::GetStyle().FramePadding.x*2);
    if(ImGui::GetItemRectMax().x+metrics.gap+width<=ImGui::GetWindowPos().x+ImGui::GetWindowContentRegionMax().x)
        ImGui::SameLine(0,metrics.gap);
}
void fitted(char const* text,bool tooltip=true) {
    auto const width=ImGui::GetContentRegionAvail().x;
    std::string visible{text};
    if(ImGui::CalcTextSize(text).x>width) {
        while(!visible.empty() && ImGui::CalcTextSize((visible+"...").c_str()).x>width) {
            auto start=visible.size()-1;
            while(start && (static_cast<unsigned char>(visible[start])&0xC0)==0x80)--start;
            visible.erase(start);
        }
        visible+="...";
    }
    ImGui::TextUnformatted(visible.c_str());
    if(tooltip && ImGui::IsItemHovered()) {ImGui::BeginTooltip();ImGui::TextUnformatted(text);ImGui::EndTooltip();}
}
std::shared_ptr<MaterialListSnapshot const> listFor(MenuModel const& model) {
    if(model.materialList)return model.materialList;
    if(model.materials.empty())return {};
    // Legacy read-only popup fixtures, kept separate from the live state API.
    auto snapshot=std::make_shared<MaterialListSnapshot>();
    for(auto const& row:model.materials)
        snapshot->requirements.push_back({row.displayName,row.nameKey,row.typeName,{},row.count,row.stackSize,{}});
    return snapshot;
}
char const* nameFor(MaterialRequirement const& row) {return row.nameKey ? textFor(*row.nameKey) : row.displayName.c_str();}
std::string nowUtc() {
    auto const clock=std::time(nullptr);std::tm time{};gmtime_s(&time,&clock);char buffer[40]{};
    std::strftime(buffer,sizeof(buffer),"%Y-%m-%dT%H:%M:%SZ",&time);return buffer;
}
void exportStatus(io::MaterialExportResult const& result) {
    using io::MaterialExportPhase;
    if(!result.accepting)ImGui::TextWrapped("%s",textFor(TextKey::MaterialsExportStopping));
    if(result.phase==MaterialExportPhase::Saving)ImGui::TextWrapped("%s",textFor(TextKey::MaterialsSaving));
    if(result.phase==MaterialExportPhase::Saved)ImGui::TextWrapped(textFor(TextKey::MaterialsSaved),result.source.c_str());
    if(result.phase==MaterialExportPhase::Cancelled)ImGui::TextWrapped("%s",textFor(TextKey::MaterialsCancelled));
    if(result.phase==MaterialExportPhase::Failed) {
        ImGui::TextWrapped("%s",textFor(TextKey::MaterialsFailed));ImGui::TextWrapped("%s",result.error.c_str());
    }
    if(!result.destination.empty()) {
        auto const utf8=result.destination.u8string();std::string path(reinterpret_cast<char const*>(utf8.data()),utf8.size());
        ImGui::TextWrapped(textFor(TextKey::MaterialsDestination),path.c_str());
    }
}
}

void renderMaterialBill(MenuModel const& model,MenuActions const& actions,UiMetrics const& metrics,float areaHeight,bool interactive) {
    auto const source=listFor(model);
    if(!model.hasLoadedStructure) {ImGui::TextDisabled("%s",textFor(TextKey::StatusNotLoaded));return;}
    if(!source) {ImGui::TextWrapped("%s",textFor(TextKey::MaterialsLoading));return;}
    static MaterialsViewState popupView;
    MaterialsViewState localView;
    auto& view=interactive && model.materialsView ? *model.materialsView : interactive ? localView : popupView;
    view.update(source);view.updatePresentation();view.drawnRows=0;
    // The rendered snapshot is the view's scaled copy, so the table, the summary
    // and the export all describe the same multiplier.
    auto const snapshot=view.cached;
    if(!snapshot) {ImGui::TextWrapped("%s",textFor(TextKey::MaterialsLoading));return;}
    auto const& summary=view.summary;
    if(snapshot->visibleScope && !snapshot->liveProgress) {
        ImGui::TextDisabled("%s",textFor(TextKey::MaterialsLedgerScanning));return;
    }
    ImGui::TextWrapped(textFor(TextKey::MaterialsOriginal),static_cast<unsigned long long>(summary.original),snapshot->requirements.size());
    ImGui::TextWrapped(textFor(TextKey::MaterialsWorking),static_cast<unsigned long long>(summary.working),
        static_cast<unsigned long long>(summary.excluded),summary.excludedKinds);
    if(summary.unknownKinds)ImGui::TextWrapped(textFor(TextKey::MaterialsUnknownKinds),summary.unknownKinds);
    if(summary.unconfirmed)ImGui::TextDisabled("%s: %llu",textFor(TextKey::MaterialsLedgerUnknown),
        static_cast<unsigned long long>(summary.unconfirmed));
    if(!snapshot->liveProgress && !snapshot->requirements.empty() && snapshot->requirements.front().progressKnown)
        ImGui::TextDisabled("%s",textFor(TextKey::MaterialsLedgerScanning));
    auto const& rows=view.presentationRows;
    ImGui::TextWrapped(textFor(TextKey::MaterialsShown),rows.size(),snapshot->requirements.size());
    if(rows.empty()) {ImGui::TextWrapped("%s",textFor(TextKey::MaterialsEmpty));return;}
    auto const font=ImGui::GetFontSize();
    auto const iconTarget=std::max(ImGui::GetTextLineHeight(),24.f*metrics.scale);
    bool const details=interactive && view.showDetails && !snapshot->requirements.empty()
        && snapshot->requirements.front().progressKnown;
    int const ignoreColumn=details?7:4;
    auto const rowHeight=std::max(iconTarget,ImGui::GetFrameHeight())+ImGui::GetStyle().CellPadding.y*2;
    auto const height=areaHeight>0 ? std::max(rowHeight+ImGui::GetFrameHeight(),areaHeight) : std::max(1.f,ImGui::GetContentRegionAvail().y);
    auto const ignoreWidth=std::max(ImGui::GetFrameHeight(),ImGui::CalcTextSize(textFor(TextKey::MaterialsIgnore)).x)+ImGui::GetStyle().FramePadding.x*2;
    auto const numberWidth=font*(view.stackNotation?10.f:4.5f);
    auto const nameWidth=std::max(font*5.f,std::min(font*17.f,ImGui::GetContentRegionAvail().x*.44f));
    auto const minWidth=nameWidth+numberWidth*(ignoreColumn-1)+ignoreWidth+2*ImGui::GetStyle().CellPadding.x*(ignoreColumn+1);
    auto const availableWidth=std::max(1.f,ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ScrollbarSize);
    bool const scroll=minWidth>availableWidth;
    ImGuiTableFlags flags=ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_RowBg|ImGuiTableFlags_ScrollY
        |ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_NoSavedSettings;
    if(scroll)flags|=ImGuiTableFlags_ScrollX;
    if(ImGui::BeginTable("##MaterialsWorkTable",ignoreColumn+1,flags,ImVec2(0,height),scroll?minWidth:0.f)) {
        ImGui::TableSetupColumn(textFor(TextKey::ColumnItem),ImGuiTableColumnFlags_WidthStretch,2.5f);
        auto column=[&](TextKey k){ImGui::TableSetupColumn(textFor(k),ImGuiTableColumnFlags_WidthStretch,1.f);};
        if(details){column(TextKey::MaterialsNeedColumn);column(TextKey::MaterialsLedgerPlaced);}
        column(details?TextKey::MaterialsLedgerRemaining:TextKey::MaterialsNeedColumn);
        if(details)column(TextKey::MaterialsLedgerUnknown);
        column(TextKey::MaterialsOwnedColumn);column(TextKey::MaterialsShortColumn);
        ImGui::TableSetupColumn(textFor(TextKey::MaterialsIgnore),ImGuiTableColumnFlags_WidthFixed,ignoreWidth);
        ImGui::TableSetupScrollFreeze(0,1);
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        // Keep the old plain header labels; click to sort, including remaining.
        auto header=[&](int col,MaterialSort key){
            ImGui::TableSetColumnIndex(col);
            auto const* label=ImGui::TableGetColumnName(col);
            ImGui::PushID(col);
            if(interactive && ImGui::Selectable((std::string(label)+"###SortMaterial").c_str(),false)){
                if(view.sortColumn==key && !view.shortageFirst)view.sortDescending=!view.sortDescending;
                else {view.sortColumn=key;view.sortDescending=key!=MaterialSort::Name;}
                view.shortageFirst=false;
            }else if(!interactive)fitted(label);
            ImGui::PopID();
        };
        int h=0;header(h++,MaterialSort::Name);
        if(details){header(h++,MaterialSort::Total);header(h++,MaterialSort::Placed);}
        header(h++,MaterialSort::Remaining);
        if(details)header(h++,MaterialSort::Unknown);
        header(h++,MaterialSort::Owned);header(h++,MaterialSort::Shortage);
        ImGui::TableSetColumnIndex(ignoreColumn);fitted(ImGui::TableGetColumnName(ignoreColumn));
        view.updatePresentation();
        ImGuiListClipper clipper;clipper.Begin(static_cast<int>(rows.size()),rowHeight);
        while(clipper.Step())for(int visible=clipper.DisplayStart;visible<clipper.DisplayEnd;++visible){
            auto const index=rows[static_cast<std::size_t>(visible)];auto const& row=snapshot->requirements[index];
            auto const identity=std::to_string(snapshot->scope.generation)+":"+std::to_string(snapshot->scope.token)+":"+row.key;
            ++view.drawnRows;ImGui::PushID(identity.c_str());ImGui::TableNextRow(ImGuiTableRowFlags_None,rowHeight);ImGui::TableSetColumnIndex(0);
            auto const iconSize=std::max(1.f,std::min(iconTarget,ImGui::GetContentRegionAvail().x*.25f));
            auto const pos=ImGui::GetCursorScreenPos();
            BlockIconView native;
            if(model.nativeMaterialIcons && ImGui::IsRectVisible(pos,{pos.x+iconSize,pos.y+iconSize})){
                std::string_view item=row.itemId.empty()?std::string_view{row.typeName}:std::string_view{row.itemId};
                if(row.sourceCells)item=row.nameKey==i18n::TextKey::MaterialWater?"minecraft:water_bucket":"minecraft:lava_bucket";
                native=model.nativeMaterialIcons(item,row.itemAux);
            }
            drawBlockIcon(model.blockIcons,row.typeName,row.itemId,pos,iconSize,native);
            ImGui::Dummy(ImVec2(iconSize,iconSize));ImGui::SameLine(0,metrics.gap*.5f);
            ImGui::BeginGroup();fitted(nameFor(row),false);
            ImGui::EndGroup();
            if(ImGui::IsItemHovered()){ImGui::BeginTooltip();ImGui::TextUnformatted(nameFor(row));ImGui::TextUnformatted(row.typeName.c_str());ImGui::TextUnformatted(row.itemId.c_str());ImGui::TextUnformatted(row.key.c_str());if(snapshot->isIgnored(index))ImGui::TextUnformatted(textFor(TextKey::MaterialsIgnored));ImGui::EndTooltip();}
            auto const shortage=snapshot->shortage(index);auto const owned=index<snapshot->available.size()?snapshot->available[index]:std::optional<int>{};
            ImGui::TableSetColumnIndex(1);
            auto number=[&](std::uint64_t n,bool tip=true){
                auto label=view.stackNotation && !row.sourceCells?formatStackCount(n,row.stackSize):std::to_string(n);
                fitted(label.c_str(),false);
                if(tip && ImGui::IsItemHovered() && !row.sourceCells)ImGui::SetTooltip("%s",formatStackCount(n,row.stackSize).c_str());
            };
            int col=1;
            if(details){
                number(row.count);ImGui::TableSetColumnIndex(++col);
                number(row.placed);ImGui::TableSetColumnIndex(++col);
            }
            number(row.remaining(),details || !row.progressKnown);
            if(ImGui::IsItemHovered() && row.progressKnown && !details){
                ImGui::BeginTooltip();
                ImGui::Text("%s: %llu",textFor(TextKey::MaterialsTotalTitle),static_cast<unsigned long long>(row.count));
                ImGui::Text("%s: %llu",textFor(TextKey::MaterialsLedgerPlaced),static_cast<unsigned long long>(row.placed));
                ImGui::Text("%s: %llu",textFor(TextKey::MaterialsLedgerUnknown),static_cast<unsigned long long>(row.unknown));
                if(!row.sourceCells)ImGui::TextUnformatted(formatStackCount(row.remaining(),row.stackSize).c_str());
                ImGui::EndTooltip();
            }
            if(details){ImGui::TableSetColumnIndex(++col);number(row.unknown);}
            ImGui::TableSetColumnIndex(++col);
            if(row.sourceCells)fitted("-");else if(owned)number(static_cast<std::uint64_t>(std::max(0,*owned)));else fitted("?");
            ImGui::TableSetColumnIndex(++col);
            bool const warn=shortage&&*shortage&&!snapshot->isIgnored(index);
            if(warn)ImGui::PushStyleColor(ImGuiCol_Text,{1.f,.72f,.34f,1.f});
            if(shortage)number(*shortage);else fitted("?");
            if(warn)ImGui::PopStyleColor();
            ImGui::TableSetColumnIndex(ignoreColumn);bool ignored=snapshot->isIgnored(index);
            ImGui::BeginDisabled(!interactive || !actions.ignoreMaterial || !snapshot->scope.generation || row.key.empty());
            if(ImGui::Checkbox("##MaterialIgnored",&ignored) && actions.ignoreMaterial)
                actions.ignoreMaterial(snapshot->scope,row.key,ignored);
            ImGui::EndDisabled();ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

void renderMaterialsPage(MenuModel& model,MenuActions const& actions,UiMetrics const& metrics) {
    if(!model.materialsView)model.materialsView=std::make_shared<MaterialsViewState>();
    auto& view=*model.materialsView;
    if(model.materialWholeList){
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x,ImGui::GetFontSize()*12.f));
        if(ImGui::BeginCombo("##MaterialScope",textFor(view.visibleScope?TextKey::MaterialsLedgerVisible:TextKey::MaterialsLedgerWhole))){
            if(ImGui::Selectable(textFor(TextKey::MaterialsLedgerWhole),!view.visibleScope))view.visibleScope=false;
            if(ImGui::Selectable(textFor(TextKey::MaterialsLedgerVisible),view.visibleScope))view.visibleScope=true;
            ImGui::EndCombo();
        }
        model.materialList=view.visibleScope && model.materialVisibleList?model.materialVisibleList:model.materialWholeList;
    }
    view.update(model.materialList);
    if(model.materialList)ImGui::TextWrapped(textFor(TextKey::MaterialsSource),model.materialList->source.c_str());
    constexpr std::array keys{TextKey::MaterialsAll,TextKey::MaterialsShortage,TextKey::MaterialsIgnored,TextKey::MaterialsLedgerRemaining};
    for(int filter=0;filter<4;++filter) {
        if(filter)nextIfFits(textFor(keys[filter]),metrics,true);
        if(ImGui::RadioButton(textFor(keys[filter]),static_cast<int>(view.filter)==filter))view.filter=static_cast<MaterialFilter>(filter);
    }
    auto const snapshot=model.materialList;
    ImGui::BeginDisabled(!model.hasLoadedStructure || !actions.requestMaterials);
    if(ImGui::Button(textFor(TextKey::MaterialRefresh)) && actions.requestMaterials)actions.requestMaterials();ImGui::EndDisabled();
    nextIfFits(textFor(TextKey::MaterialsOptions),metrics);
    if(ImGui::Button(textFor(TextKey::MaterialsOptions)))ImGui::OpenPopup("##MaterialOptions");
    if(ImGui::BeginPopup("##MaterialOptions")){
        if(model.materialWholeList && ImGui::Checkbox(textFor(TextKey::MaterialsLedgerHudWhole),&model.materialHudWhole) && actions.setMaterialHudWhole)
            actions.setMaterialHudWhole(model.materialHudWhole);
        ImGui::Checkbox(textFor(TextKey::MaterialsLedgerStacks),&view.stackNotation);
        ImGui::Checkbox(textFor(TextKey::MaterialsDetails),&view.showDetails);
        ImGui::EndPopup();
    }
    // Build multiplier (MAT-02). The text buffer lives in the view, not in this
    // function: a local buffer would be rebuilt from the committed value on
    // every frame and the typed digits would vanish before Enter. The edit is
    // committed on Enter, on deactivation (clicking away) or through the +/-
    // controls, and only when the text parses to an admissible integer, so a
    // rejected value can never look like a successful one.
    ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(textFor(TextKey::MaterialsMultiplier));
    ImGui::SameLine(0,metrics.gap*.5f);
    view.seedMultiplierText();
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("9999").x+ImGui::GetStyle().FramePadding.x*2);
    bool const submitted=ImGui::InputText("##MaterialMultiplier",view.multiplierText.data(),
        view.multiplierText.size(),ImGuiInputTextFlags_CharsDecimal|ImGuiInputTextFlags_EnterReturnsTrue);
    bool const active=ImGui::IsItemActive();
    bool const deactivated=ImGui::IsItemDeactivatedAfterEdit();
    view.multiplierEditing=active;
    if(submitted || deactivated) {
        if(!view.commitMultiplierText())ImGui::OpenPopup("##MaterialMultiplierInvalid");
    }
    if(ImGui::IsItemHovered()) {ImGui::BeginTooltip();ImGui::TextUnformatted(textFor(TextKey::MaterialsMultiplierHint));ImGui::EndTooltip();}
    // Explicit +/- controls: the same admissible range as the text field, so a
    // user who cannot type into the field can still change the value.
    ImGui::SameLine(0,metrics.gap*.5f);
    if(ImGui::Button("-##MaterialMultiplierStep"))view.stepMultiplier(-1);
    ImGui::SameLine(0,metrics.gap*.5f);
    if(ImGui::Button("+##MaterialMultiplierStep"))view.stepMultiplier(1);
    if(ImGui::BeginPopup("##MaterialMultiplierInvalid")) {
        ImGui::TextWrapped("%s",textFor(TextKey::MaterialsMultiplierInvalid));ImGui::EndPopup();
    }
    // Rebuild in the same frame so the table, the totals and the export button
    // below all describe the multiplier the user just committed.
    view.update(model.materialList);
    // State the applied value and its scope explicitly. The user reported the
    // multiplier "behaving incorrectly"; the most likely cause is assuming it
    // also scales the HUD or the placement report, which it deliberately does
    // not (those act on one build).
    if(view.multiplier>1) {
        ImGui::TextWrapped(textFor(TextKey::MaterialsMultiplierApplied),
            static_cast<unsigned long long>(view.multiplier));
        ImGui::TextDisabled("%s",textFor(TextKey::MaterialsMultiplierScopeHud));
    }
    // First viewport: filters, applied multiplier, known shortage, inventory table.
    // The shortage summary deliberately excludes ignored rows and never counts unknown inventory as zero.
    if(view.cached){
        ImGui::PushStyleColor(ImGuiCol_Text,view.knownShortage?ImVec4{1.f,.72f,.34f,1.f}:ImGui::GetStyleColorVec4(ImGuiCol_Text));
        ImGui::TextWrapped(textFor(TextKey::MaterialsShortageSummary),static_cast<unsigned long long>(view.knownShortage),view.shortageKinds);
        ImGui::PopStyleColor();
    }
    ImGui::SetNextItemWidth(-1.f);
    ImGui::InputTextWithHint("##MaterialSearch",textFor(TextKey::MaterialsSearch),view.search.data(),view.search.size());
    ImGui::Checkbox(textFor(TextKey::MaterialsSortShortage),&view.shortageFirst);
    renderSection("##Materials",textFor(view.visibleScope?TextKey::MaterialsLedgerVisible:TextKey::MaterialsTotalTitle),metrics,[&] {
        renderMaterialBill(model,actions,metrics,metrics.viewport.y*.52f,true);
    });
    ImGui::SeparatorText(textFor(TextKey::MaterialsExport));
    if(view.search[0]||view.shortageFirst)ImGui::TextWrapped("%s",textFor(TextKey::MaterialsSearchExportHint));
    nextIfFits(textFor(TextKey::MaterialsRestore),metrics);
    ImGui::BeginDisabled(!snapshot || snapshot->ignored.empty() || !actions.clearIgnoredMaterials);
    if(ImGui::Button(textFor(TextKey::MaterialsRestore)) && snapshot && actions.clearIgnoredMaterials)actions.clearIgnoredMaterials(snapshot->scope);
    ImGui::EndDisabled();nextIfFits(textFor(TextKey::MaterialsExport),metrics);
    // Export body choice; shares the atomic writer with the TSV, only the body
    // renderer differs. Labels are the technical format names in every locale.
    constexpr std::array formatOptions{std::pair{io::MaterialExportFormat::Tsv,TextKey::MaterialsFormatTsv},
        std::pair{io::MaterialExportFormat::JeCsv,TextKey::MaterialsFormatCsv},
        std::pair{io::MaterialExportFormat::JeJson,TextKey::MaterialsFormatJson}};
    for(auto const& [formatValue,formatKey] : formatOptions) {
        if(formatValue!=io::MaterialExportFormat::Tsv)nextIfFits(textFor(formatKey),metrics,true);
        if(ImGui::RadioButton(textFor(formatKey),view.exportFormat==formatValue))view.exportFormat=formatValue;
    }
    bool const canExport=view.cached && model.hasLoadedStructure && actions.exportMaterials
        && model.materialExport.accepting && model.materialExport.phase!=io::MaterialExportPhase::Saving
        && (!view.cached->visibleScope || view.cached->liveProgress);
    ImGui::BeginDisabled(!canExport);
    if(ImGui::Button(textFor(TextKey::MaterialsExport)) && canExport) {
        // Export the scaled view so the saved file matches what the user sees.
        io::MaterialExportRequest request;request.snapshot=view.cached;request.filter=view.filter;request.capturedAt=nowUtc();
        request.format=view.exportFormat;
        request.names.reserve(view.cached->requirements.size());
        for(auto const& row:view.cached->requirements)request.names.emplace_back(nameFor(row));
        actions.exportMaterials(std::move(request));
    }
    ImGui::EndDisabled();
    exportStatus(model.materialExport);
    ImGui::TextWrapped("%s",textFor(TextKey::MaterialsTotalHint));
    // Read-only shortcut reminder. The binding itself is edited only on the
    // Hotkeys page, so this page never holds a second key editor.
    renderHotkeySummary(model, HotkeyId::OpenMaterials);
    ImGui::Separator();
    if(ImGui::CollapsingHeader(textFor(TextKey::MaterialsHelp))) {
        ImGui::TextWrapped("%s",textFor(TextKey::MaterialsScope));
        ImGui::TextWrapped("%s",textFor(TextKey::MaterialsInventoryHint));
        ImGui::TextWrapped("%s",textFor(TextKey::MaterialsExportHint));
        ImGui::TextWrapped("%s",textFor(TextKey::BlockIconHint));
    }

    // No duplicate verifier material table: use the shared live ledger above.
}
}
