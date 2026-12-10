#include "ui/MenuPages.h"
#include "ui/PresentationText.h"
#include "ui/MenuWidgets.h"
#include <cmath>
#include <cstdio>

namespace lholo::ui {
namespace {
using namespace structure;
using i18n::TextKey;
constexpr std::array kinds{VerificationState::Missing, VerificationState::WrongType,
    VerificationState::WrongState, VerificationState::Extra};
constexpr std::array categoryKeys{TextKey::VerifierMissing, TextKey::VerifierWrongType,
    TextKey::VerifierWrongState, TextKey::VerifierExtra};
constexpr std::array categoryColors{ImVec4{1.f,.40f,.44f,1.f}, ImVec4{1.f,.65f,.32f,1.f},
    ImVec4{.98f,.85f,.36f,1.f}, ImVec4{.42f,.73f,1.f,1.f}};

std::string blockLabel(std::string_view value) {
    auto name = verifierBlockParts(value).first;
    if (name.starts_with("minecraft:")) name.remove_prefix(10);
    return std::string{name};
}
std::string fittedText(std::string text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    while (!text.empty() && ImGui::CalcTextSize((text + "...").c_str()).x > width) {
        auto start = text.size() - 1;
        while (start && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) --start;
        text.erase(start);
    }
    return text + "...";
}
void sameLineIfFits(float width, UiMetrics const& metrics) {
    if (ImGui::GetItemRectMax().x + metrics.gap + width <=
        ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
        ImGui::SameLine(0, metrics.gap);
}
float buttonWidth(char const* label) {
    return ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2;
}
bool samePair(Mismatch const& a, Mismatch const& b) {
    return a.kind == b.kind && a.expected == b.expected && a.actual == b.actual;
}
} // namespace

bool renderVerificationToolbar(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics) {
    using schematic::VerificationPhase;
    auto const tr = [](TextKey key) { return i18n::tr(key); };
    auto const& snap = model.schematic;
    if (!model.verifierView) model.verifierView = std::make_shared<VerifierViewState>();
    auto& view = *model.verifierView;
    auto const report = snap.report; // Immutable snapshot held for this entire frame.
    view.update(report, snap.filter);
    auto const placement = selectedPlacement(snap.session.document);
    bool const busy = snap.phase == VerificationPhase::Queued || snap.phase == VerificationPhase::Running;
    bool const canVerify = snap.worldAvailable && placement && snap.session.writable && snap.activeProjectionAvailable && !busy;
    ImGui::BeginDisabled(!canVerify || !actions.verifySchematic);
    if (ImGui::Button(tr(TextKey::VerifierStart)) && canVerify && actions.verifySchematic) {
        actions.verifySchematic(); ImGui::EndDisabled(); return false;
    }
    ImGui::EndDisabled();
    sameLineIfFits(buttonWidth(tr(TextKey::VerifierCancel)), metrics);
    ImGui::BeginDisabled(!busy || !actions.cancelVerification);
    if (ImGui::Button(tr(TextKey::VerifierCancel)) && busy && actions.cancelVerification) {
        actions.cancelVerification(); ImGui::EndDisabled(); return false;
    }
    ImGui::EndDisabled();
    sameLineIfFits(buttonWidth(tr(TextKey::VerifierReset)), metrics);
    ImGui::BeginDisabled(!actions.resetVerification || (!report && snap.phase == VerificationPhase::NotVerified));
    if (ImGui::Button(tr(TextKey::VerifierReset)) && actions.resetVerification) {
        actions.resetVerification(); view.search.fill(0); view.cachedReport.reset();
        ImGui::EndDisabled(); return false;
    }
    ImGui::EndDisabled();
    constexpr std::array phaseKeys{TextKey::VerifierIdle, TextKey::VerifierWaiting, TextKey::VerifierRunning,
        TextKey::VerifierDone, TextKey::VerifierStopped};
    auto const phaseLabel = tr(phaseKeys[static_cast<std::size_t>(snap.phase)]);
    sameLineIfFits(busy ? 160.f * metrics.scale : ImGui::CalcTextSize(phaseLabel).x, metrics);
    if (busy && report) {
        char progress[80]{}; std::snprintf(progress, sizeof(progress), "%s %.0f%%", phaseLabel,
            std::clamp(report->progress, 0.f, 1.f) * 100.f);
        ImGui::ProgressBar(std::clamp(report->progress, 0.f, 1.f), ImVec2(-1, 0), progress);
    } else ImGui::TextUnformatted(phaseLabel);
    return true;
}

void renderVerificationPage(MenuModel& model, MenuActions const& actions, UiMetrics const& metrics, bool includeToolbar) {
    using schematic::VerificationPhase;
    auto const tr = [](TextKey key) { return i18n::tr(key); };
    if (includeToolbar && !renderVerificationToolbar(model, actions, metrics)) return;
    // Read-only shortcut reminder. The verification shortcut is edited on the
    // Hotkeys page, which is the only place a key can be changed.
    auto const& snap = model.schematic;
    if (!model.verifierView) model.verifierView = std::make_shared<VerifierViewState>();
    auto& view = *model.verifierView;
    auto const report = snap.report; // Immutable snapshot held for this entire frame.
    view.update(report, snap.filter);
    bool const busy = snap.phase == VerificationPhase::Queued || snap.phase == VerificationPhase::Running;
    if (!snap.status.empty()) ImGui::TextWrapped("%s", presentationStatus(snap.status).c_str());
    if (ImGui::RadioButton(tr(TextKey::VerifierAll), !view.errorsOnly)) view.errorsOnly = false;
    sameLineIfFits(buttonWidth(tr(TextKey::VerifierErrorsOnly)), metrics);
    if (ImGui::RadioButton(tr(TextKey::VerifierErrorsOnly), view.errorsOnly)) view.errorsOnly = true;
    sameLineIfFits(buttonWidth("?"), metrics);
    if (ImGui::Button("?##VerifierHelp")) ImGui::OpenPopup("##VerifierHelpPopup");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr(TextKey::VerifierHelp));
    if (ImGui::BeginPopup("##VerifierHelpPopup")) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(440.f * metrics.scale, metrics.viewport.x * .7f));
        ImGui::TextUnformatted(tr(TextKey::VerifierHelp));
        ImGui::Separator();
        ImGui::TextWrapped("%s", tr(TextKey::VerifierManualHint));
        ImGui::TextWrapped("%s", tr(TextKey::VerifierCountHint));
        ImGui::TextWrapped("%s", tr(TextKey::VerifierCoordinateHint));
        ImGui::TextWrapped("%s", tr(TextKey::BlockIconHint));
        renderHotkeySummary(model, HotkeyId::OpenVerification);
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
    }
    if (busy) {
        if (report) ImGui::Text(tr(TextKey::VerifierChecked), static_cast<unsigned long long>(report->checked));
        ImGui::TextWrapped("%s", tr(snap.phase == VerificationPhase::Queued ? TextKey::VerifierQueued : TextKey::SchematicPending));
        return;
    }
    if (!report) {
        ImGui::TextWrapped("%s", tr(snap.phase == VerificationPhase::Cancelled ? TextKey::VerifierCancelled : TextKey::VerifierNotVerified));
        return;
    }
    auto const& tally = report->tally;
    auto const errors = tally.missing + tally.wrongType + tally.wrongState + tally.extra;
    ImGui::TextWrapped(tr(TextKey::VerifierTotals), static_cast<unsigned long long>(errors),
        static_cast<unsigned long long>(tally.correct), static_cast<unsigned long long>(tally.unknown + tally.unknownAir));
    constexpr std::array filters{MistakeFilter::Mistakes, MistakeFilter::Missing, MistakeFilter::WrongType, MistakeFilter::WrongState, MistakeFilter::Extra};
    constexpr std::array filterKeys{TextKey::SchematicFilterAll, TextKey::VerifierMissing, TextKey::VerifierWrongType, TextKey::VerifierWrongState, TextKey::VerifierExtra};
    auto const filter = snap.filter;
    char const* filterLabel = tr(TextKey::SchematicFilterWrong);
    for (std::size_t i = 0; i < filters.size(); ++i) if (filter == filters[i]) filterLabel = tr(filterKeys[i]);
    std::array counts{errors, tally.missing, tally.wrongType, tally.wrongState, tally.extra};
    ImGui::BeginDisabled(!actions.setMistakeFilter);
    for (std::size_t i = 0; i < filters.size(); ++i) {
        auto const label = std::string{tr(filterKeys[i])} + " (" + std::to_string(counts[i]) + ")";
        if (i) sameLineIfFits(buttonWidth(label.c_str()), metrics);
        ImGui::PushID(static_cast<int>(filters[i]));
        if (filter == filters[i]) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
        bool const changed = ImGui::Button(label.c_str());
        if (filter == filters[i]) ImGui::PopStyleColor();
        ImGui::PopID();
        if (changed && actions.setMistakeFilter && filter != filters[i]) {
            actions.setMistakeFilter(filters[i]);
            ImGui::EndDisabled();
            return; // The callback changes the report stamp. No stale row actions.
        }
    }
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##VerifierSearch", tr(TextKey::VerifierSearch), view.search.data(), view.search.size());
    view.update(report, filter);
    auto const searching = !view.cachedSearch.empty();
    if (!metrics.compact || searching) ImGui::TextWrapped(tr(TextKey::VerifierFilterStatus),
        tr(view.errorsOnly ? TextKey::VerifierErrorsOnly : TextKey::VerifierAll),
        filterLabel, searching ? view.search.data() : tr(TextKey::VerifierNoSearch));
    if (report->truncated) ImGui::TextWrapped("%s", tr(TextKey::SchematicTruncated));
    auto const line = ImGui::GetTextLineHeightWithSpacing();
    bool const sideBySide = !metrics.compact && ImGui::GetContentRegionAvail().x >= 800.f * metrics.scale;
    auto const panelHeight = sideBySide ? std::max(line * 8, ImGui::GetContentRegionAvail().y - metrics.gap) : line * 8;
    auto const listWidth = sideBySide ? ImGui::GetContentRegionAvail().x * .58f : 0.f;
    if (ImGui::BeginChild("##MismatchList", ImVec2(listWidth, panelHeight), ImGuiChildFlags_Borders)) {
        if (!view.errorsOnly && filter == MistakeFilter::Mistakes && !searching) {
            for (auto const normal : {true, false}) {
                auto label = std::string{tr(normal ? TextKey::VerifierCorrect : TextKey::VerifierUnknown)} + " (" +
                    std::to_string(normal ? tally.correct : tally.unknown + tally.unknownAir) + ")";
                ImGui::PushStyleColor(ImGuiCol_Text, normal ? ImVec4{.45f,.87f,.60f,1.f} : ImVec4{.68f,.71f,.78f,1.f});
                bool const open = ImGui::CollapsingHeader(label.c_str()); ImGui::PopStyleColor();
                if (open) ImGui::TextWrapped("%s", tr(TextKey::VerifierSummaryOnly));
            }
        }
        std::array counts{tally.missing, tally.wrongType, tally.wrongState, tally.extra};
        std::size_t visibleGroups{};
        for (std::size_t category = 0; category < kinds.size(); ++category) {
            auto const& indices = view.categories[static_cast<std::size_t>(kinds[category])];
            visibleGroups += indices.size();
            if (!matchesFilter(kinds[category], filter)) continue;
            ImGui::PushID(static_cast<int>(kinds[category]));
            auto label = std::string{tr(categoryKeys[category])} + " (" + std::to_string(counts[category]) + ")###Category";
            ImGui::PushStyleColor(ImGuiCol_Text, categoryColors[category]);
            bool const open = ImGui::CollapsingHeader(label.c_str(), indices.empty() ? 0 : ImGuiTreeNodeFlags_DefaultOpen);
            ImGui::PopStyleColor();
            if (open) {
                if (!indices.empty() && ImGui::BeginTable("##VerifierPairs", 3, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
                    bool const narrow = ImGui::GetContentRegionAvail().x < 460.f * metrics.scale;
                    ImGui::TableSetupColumn(tr(narrow ? TextKey::VerifierExpectedShort : TextKey::VerifierExpected), ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn(tr(narrow ? TextKey::VerifierActualShort : TextKey::VerifierActual), ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn(tr(TextKey::VerifierShownCount), ImGuiTableColumnFlags_WidthFixed,
                        ImGui::CalcTextSize(tr(TextKey::VerifierShownCount)).x + metrics.gap);
                    ImGui::TableHeadersRow();
                    auto const iconSize=std::max(ImGui::GetTextLineHeight(),24.f*metrics.scale);
                    auto const rowHeight=iconSize+ImGui::GetStyle().CellPadding.y*2;
                    ImGuiListClipper clipper; clipper.Begin(static_cast<int>(indices.size()),rowHeight);
                    while (clipper.Step()) for (int n = clipper.DisplayStart; n < clipper.DisplayEnd; ++n) {
                        auto const& group = view.groups[indices[n]];
                        auto const& row = report->mismatches[group.indices.front()];
                        ImGui::PushID(static_cast<int>(group.indices.front()));
                        ImGui::TableNextRow(ImGuiTableRowFlags_None,rowHeight); ImGui::TableSetColumnIndex(0);
                        auto const width = ImGui::GetContentRegionAvail().x;
                        bool const selected = snap.target && samePair(*snap.target, row);
                        auto const expectedPos=ImGui::GetCursorScreenPos();
                        // Selectable expands its hitbox by half ItemSpacing.
                        // Table rows use CellPadding instead. Match those bounds
                        // here so the previous row cannot capture this row's top.
                        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                            ImVec2(ImGui::GetStyle().ItemSpacing.x,ImGui::GetStyle().CellPadding.y*2));
                        bool const clicked=ImGui::Selectable("##MismatchRow", selected,
                            ImGuiSelectableFlags_SpanAllColumns | (!actions.selectMistake ? ImGuiSelectableFlags_Disabled : 0),
                            ImVec2(0, iconSize));
                        ImGui::PopStyleVar();
                        if (clicked && actions.selectMistake)
                            actions.selectMistake(report->stamp, group.indices.front());
                        if (ImGui::IsItemHovered()) {
                            ImGui::BeginTooltip(); ImGui::PushTextWrapPos(450.f * metrics.scale);
                            ImGui::TextWrapped("%s: %s\n%s: %s", tr(TextKey::VerifierExpected), row.expected.c_str(), tr(TextKey::VerifierActual), row.actual.c_str());
                            ImGui::PopTextWrapPos(); ImGui::EndTooltip();
                        }
                        auto const shownSize=std::min(iconSize,std::max(1.f,width));
                        drawBlockIcon(model.blockIcons,row.expected,{},expectedPos,shownSize);
                        auto const text = fittedText(blockLabel(row.expected), std::max(1.f,width-shownSize-metrics.gap*.5f));
                        ImGui::GetWindowDrawList()->AddText({expectedPos.x+shownSize+metrics.gap*.5f,
                            expectedPos.y+(iconSize-ImGui::GetTextLineHeight())*.5f},ImGui::GetColorU32(ImGuiCol_Text),text.c_str());
                        ImGui::TableSetColumnIndex(1);
                        auto const actualPos=ImGui::GetCursorScreenPos();
                        auto const actualWidth=ImGui::GetContentRegionAvail().x;
                        auto const actualSize=std::min(iconSize,std::max(1.f,actualWidth));
                        drawBlockIcon(model.blockIcons,row.actual,{},actualPos,actualSize);
                        ImGui::Dummy(ImVec2(actualSize,iconSize));ImGui::SameLine(0,metrics.gap*.5f);
                        ImGui::TextUnformatted(fittedText(blockLabel(row.actual),ImGui::GetContentRegionAvail().x).c_str());
                        ImGui::TableSetColumnIndex(2); ImGui::Text("%zu", group.indices.size());
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::PopID();
        }
        if (!visibleGroups) ImGui::TextWrapped("%s", tr(TextKey::VerifierNoRows));
    }
    ImGui::EndChild();
    if (sideBySide) ImGui::SameLine(0, metrics.gap); else ImGui::Spacing();
    auto const detailFlags = ImGuiChildFlags_Borders | (sideBySide ? 0 : ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysAutoResize);
    if (ImGui::BeginChild("##VerifierDetails", ImVec2(0, sideBySide ? panelHeight : 0), detailFlags,
        sideBySide ? 0 : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::TextUnformatted(tr(TextKey::VerifierDetails)); ImGui::Separator();
        ImGui::BeginDisabled(view.groups.empty() || !actions.cycleMistake);
        if (ImGui::Button(tr(TextKey::SchematicNearest)) && actions.cycleMistake) actions.cycleMistake(filter);
        ImGui::EndDisabled();
        auto selected = view.groups.end();
        if (snap.target) selected = std::find_if(view.groups.begin(), view.groups.end(), [&](auto const& group) {
            return samePair(*snap.target, report->mismatches[group.indices.front()]);
        });
        if (selected == view.groups.end()) ImGui::TextWrapped("%s", tr(TextKey::VerifierSelectHint));
        else {
            auto const& row = report->mismatches[selected->indices.front()];
            for(auto const expected:{true,false}) {
                auto const& value=expected ? row.expected : row.actual;
                auto const iconSize=std::min(36.f*metrics.scale,ImGui::GetContentRegionAvail().x*.25f);
                drawBlockIcon(model.blockIcons,value,{},ImGui::GetCursorScreenPos(),iconSize);
                ImGui::Dummy(ImVec2(iconSize,iconSize));ImGui::SameLine(0,metrics.gap*.5f);
                ImGui::TextWrapped("%s: %s",tr(expected ? TextKey::VerifierExpected : TextKey::VerifierActual),
                    std::string{verifierBlockParts(value).first}.c_str());
            }
            ImGui::Text("%s: %zu", tr(TextKey::VerifierRetained), selected->indices.size());
            if (searching && !verifierMatchesSearch(row, view.cachedSearch)) ImGui::TextWrapped("%s", tr(TextKey::VerifierSelectionHidden));
            ImGui::BeginDisabled(!actions.clearMistakeTarget);
            if (ImGui::Button(tr(TextKey::VerifierClearHighlight)) && actions.clearMistakeTarget) actions.clearMistakeTarget();
            ImGui::EndDisabled();
            ImGui::TextWrapped("%s", tr(TextKey::VerifierCoordinates));
            if (ImGui::BeginChild("##VerifierCoordinates", ImVec2(0, line * 6), ImGuiChildFlags_Borders)) {
                ImGuiListClipper clipper; clipper.Begin(static_cast<int>(selected->indices.size()));
                while (clipper.Step()) for (int n = clipper.DisplayStart; n < clipper.DisplayEnd; ++n) {
                    auto const index = selected->indices[n]; auto const& coordinate = report->mismatches[index];
                    char label[160]{}; std::snprintf(label, sizeof(label), "%lld, %lld, %lld  (%.1f)",
                        coordinate.world.x, coordinate.world.y, coordinate.world.z, std::sqrt(coordinate.distanceSquared));
                    ImGui::PushID(static_cast<int>(index));
                    if (ImGui::Selectable(label, snap.target && schematic::sameMismatch(*snap.target, coordinate),
                        !actions.selectMistake ? ImGuiSelectableFlags_Disabled : 0) && actions.selectMistake)
                        actions.selectMistake(report->stamp, index);
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            auto const changes = verifierStateChanges(row.expected, row.actual);
            if (!changes.empty() && ImGui::BeginTable("##VerifierStateChanges", 3,
                ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn(tr(TextKey::VerifierStateProperty));
                ImGui::TableSetupColumn(tr(TextKey::VerifierActualShort));
                ImGui::TableSetupColumn(tr(TextKey::VerifierExpectedShort));
                ImGui::TableHeadersRow();
                for (auto const& change : changes) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0); ImGui::TextWrapped("%s", change.name.c_str());
                    ImGui::TableSetColumnIndex(1); ImGui::TextWrapped("%s", change.actual ? change.actual->c_str() : tr(TextKey::VerifierNoState));
                    ImGui::TableSetColumnIndex(2); ImGui::TextWrapped("%s", change.expected ? change.expected->c_str() : tr(TextKey::VerifierNoState));
                }
                ImGui::EndTable();
            }
            // Keep the full source states accessible, including equal properties.
            if (ImGui::CollapsingHeader(tr(TextKey::VerifierFullStates))) {
                auto const expectedState = verifierBlockParts(row.expected).second;
                auto const actualState = verifierBlockParts(row.actual).second;
                ImGui::TextWrapped("%s: %s", tr(TextKey::VerifierExpectedState), expectedState.empty() ? tr(TextKey::VerifierNoState) : std::string{expectedState}.c_str());
                ImGui::TextWrapped("%s: %s", tr(TextKey::VerifierActualState), actualState.empty() ? tr(TextKey::VerifierNoState) : std::string{actualState}.c_str());
            }

        }
    }
    ImGui::EndChild();
}
} // namespace lholo::ui
