#pragma once
#include "input/RadialMenu.h"
#include "i18n/Message.h"
#include "imgui.h"

namespace lholo::ui {
inline char const* radialLabel(int id) {
    using K = i18n::TextKey;
    constexpr K keys[]{K::RadialNone, K::RadialVisibility, K::PageMaterials, K::RadialNext,
        K::ModeEasy, K::RadialAll, K::PageVerification, K::RadialPrev, K::ModeEasyMulti,
        K::ModeManual, K::ModeRange, K::PagePlaced, K::PageFiles};
    static_assert(std::size(keys) == static_cast<int>(input::RadialAction::Count));
    return i18n::tr(keys[input::validAction(id) ? id : 0]);
}

inline void radialEditor(input::RadialLayout& layout) {
    ImGui::Separator();
    ImGui::TextUnformatted(i18n::tr(i18n::TextKey::HotkeyRadial));
    ImGui::TextWrapped("%s", i18n::tr(i18n::TextKey::RadialHint));
    for (int i = 0; i < 8; ++i) {
        ImGui::PushID(i);
        // Render the direction geometrically, including on fonts without diagonal arrows.
        float const width = ImGui::GetFrameHeight();
        auto pos = ImGui::GetCursorScreenPos();
        float const angle = i*.7853981634f;
        auto point = [&](float u, float v) {
            return ImVec2{pos.x+width*(.5f+u*std::sin(angle)+v*std::cos(angle)),
                          pos.y+width*(.5f-u*std::cos(angle)+v*std::sin(angle))};
        };
        auto* draw = ImGui::GetWindowDrawList();
        auto const color = ImGui::GetColorU32(ImGuiCol_Text);
        draw->AddLine(point(-.3f,0), point(.2f,0), color, 2.f);
        draw->AddTriangleFilled(point(.33f,0), point(.04f,-.18f), point(.04f,.18f), color);
        ImGui::Dummy({width,width});
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##action", radialLabel(layout[i]))) {
            for (int j = 0; input::validAction(j); ++j) {
                if (ImGui::Selectable(radialLabel(j), layout[i] == j)) layout[i] = j;
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if (ImGui::Button(i18n::tr(i18n::TextKey::RadialReset))) layout = input::defaultRadial;
}

inline void drawRadial(input::RadialLayout const& layout, int selected) {
    auto const size = ImGui::GetIO().DisplaySize;
    ImVec2 const center{size.x*.5f, size.y*.5f};
    float const radius = input::radialDeadZone(size.x,size.y)/.29f;
    if (radius < 1.f) return;
    auto* draw = ImGui::GetForegroundDrawList();
    auto point = [&](float a, float r) {
        return ImVec2{center.x + std::sin(a)*radius*r, center.y - std::cos(a)*radius*r};
    };
    constexpr float step = .7853981634f;
    for (int i = 0; i < 8; ++i) {
        float const angle = step*i;
        bool const active = selected == i;
        auto const fill = active ? IM_COL32(14,116,152,248) : IM_COL32(15,23,39,226);
        float const outer = active ? 1.f : .97f;
        // A thick arc keeps the center clear without triangulating a concave polygon.
        for (int j = 0; j <= 20; ++j) draw->PathLineTo(point(angle + (j-10)*.037f, (.32f+outer)*.5f));
        draw->PathStroke(fill, 0, radius*(outer-.32f));
        if (!layout[i] && !active) continue;
        auto const pos = point(angle, .64f);
        auto const label = radialLabel(layout[i]);
        auto const bounds = ImGui::CalcTextSize(label);
        float const scale = std::min(1.f, radius*(i%4 == 0 ? .41f : .49f)/std::max(1.f,bounds.x));
        draw->AddText(ImGui::GetFont(), ImGui::GetFontSize()*scale,
            {pos.x-bounds.x*scale*.5f, pos.y-bounds.y*scale*.5f}, IM_COL32_WHITE, label);
    }
    draw->AddCircle(center, radius*.29f, IM_COL32(196,230,255,190), 48, 1.5f);
}
} // namespace lholo::ui
