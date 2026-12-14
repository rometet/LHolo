#pragma once
#include "structure/MaterialList.h"
#include "structure/MaterialMultiplier.h"
#include "io/MaterialExport.h"
#include <array>
#include <cstdio>
#include <memory>
namespace lholo::ui {
enum class MaterialSort { Total, Name, Placed, Remaining, Unknown, Owned, Shortage };
struct MaterialsViewState {
    structure::detail::MaterialFilter filter{};
    // Persisted only for the session work view; the export format is a click-time
    // choice like filter, not a saved setting.
    io::MaterialExportFormat exportFormat{io::MaterialExportFormat::Tsv};
    // Build multiplier for the work view (MAT-02). It scales the *requirement*
    // side only: carried inventory is a real observed quantity and is never
    // scaled. The projection HUD, the verifier and the silent material grab all
    // keep using the unscaled requirement, because they act on one build.
    std::uint64_t multiplier{1};
    // Text the user is typing. Owned here, not by the per-frame page, because a
    // local buffer would be rebuilt from `multiplier` on every frame and the
    // typed digits would disappear before the commit. The buffer is only
    // re-seeded from `multiplier` while the field is not being edited.
    std::array<char, 8> multiplierText{};
    bool multiplierTextSeeded{};
    bool multiplierEditing{};
    // The snapshot actually rendered: identical to the published one when the
    // multiplier is 1, otherwise a scaled copy owned by this view.
    std::shared_ptr<structure::detail::MaterialListSnapshot const> cached;
    // The unscaled publication this view was built from, so a multiplier change
    // can rebuild without the caller re-supplying the snapshot.
    std::shared_ptr<structure::detail::MaterialListSnapshot const> cachedSource;
    structure::detail::MaterialFilter cachedFilter{};
    std::uint64_t cachedMultiplier{1};
    std::vector<std::size_t> visible;
    structure::detail::MaterialListSummary summary;
    std::uint64_t knownShortage{};
    std::size_t shortageKinds{};
    std::array<char,128> search{};
    bool shortageFirst{}, visibleScope{}, stackNotation{}, showDetails{};
    std::string cachedSearch;
    bool cachedShortageFirst{};
    MaterialSort sortColumn{MaterialSort::Total},cachedSortColumn{MaterialSort::Total};
    bool sortDescending{true},cachedSortDescending{true};
    i18n::Language cachedLanguage{};
    std::size_t cachedPresentationRevision{static_cast<std::size_t>(-1)};
    std::vector<std::size_t> presentationRows;
    std::size_t rebuilds{}, drawnRows{};
    void updatePresentation() {
        auto lang=i18n::language();
        if(cachedPresentationRevision==rebuilds && cachedSearch==search.data() && cachedShortageFirst==shortageFirst && cachedLanguage==lang && cachedSortColumn==sortColumn && cachedSortDescending==sortDescending)return;
        cachedPresentationRevision=rebuilds;cachedSearch=search.data();cachedShortageFirst=shortageFirst;cachedLanguage=lang;cachedSortColumn=sortColumn;cachedSortDescending=sortDescending;
        presentationRows.clear();if(!cached)return;
        auto lower=[](std::string value){for(auto& c:value)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');return value;};
        auto query=lower(cachedSearch);
        for(auto i:visible){auto const& row=cached->requirements[i];
            if(query.empty() || lower(row.nameKey?i18n::tr(*row.nameKey):row.displayName).find(query)!=std::string::npos || lower(row.typeName).find(query)!=std::string::npos || lower(row.itemId).find(query)!=std::string::npos)presentationRows.push_back(i);
        }
        auto const key=shortageFirst?MaterialSort::Shortage:sortColumn;
        bool const descending=shortageFirst||sortDescending;
        auto numeric=[&](std::size_t i)->std::optional<std::uint64_t>{
            auto const& row=cached->requirements[i];
            switch(key){
            case MaterialSort::Total:return row.count;
            case MaterialSort::Placed:return row.placed;
            case MaterialSort::Remaining:return row.remaining();
            case MaterialSort::Unknown:return row.unknown;
            case MaterialSort::Owned:
                if(i<cached->available.size() && cached->available[i])return static_cast<std::uint64_t>(std::max(0,*cached->available[i]));
                return std::nullopt;
            case MaterialSort::Shortage:return cached->shortage(i);
            default:return std::nullopt;
            }
        };
        std::stable_sort(presentationRows.begin(),presentationRows.end(),[&](auto a,auto b){
            if(cached->isIgnored(a)!=cached->isIgnored(b))return !cached->isIgnored(a);
            if(key==MaterialSort::Name){
                auto const name=[&](auto i){auto const& r=cached->requirements[i];return std::string_view{r.nameKey?i18n::tr(*r.nameKey):r.displayName.c_str()};};
                auto x=name(a),y=name(b);return descending?x>y:x<y;
            }
            auto x=numeric(a),y=numeric(b);
            if(x.has_value()!=y.has_value())return x.has_value();
            return descending?x.value_or(0)>y.value_or(0):x.value_or(0)<y.value_or(0);
        });

    }

    // Seeds the edit buffer from the committed multiplier. Called by the page
    // before drawing the field; a no-op while the user is typing so the digits
    // are not overwritten mid-edit.
    void seedMultiplierText(bool force = false) {
        if (!force && multiplierEditing && multiplierTextSeeded) return;
        std::snprintf(multiplierText.data(), multiplierText.size(), "%llu",
            static_cast<unsigned long long>(multiplier));
        multiplierTextSeeded = true;
    }
    // Commits the typed text. Returns false (and restores the committed value
    // into the buffer) when the text is not an admissible multiplier, so a
    // rejected edit can never look like a successful one.
    bool commitMultiplierText() {
        auto const parsed = structure::material_rules::parseMaterialMultiplier(multiplierText.data());
        if (!parsed) {
            seedMultiplierText(true);
            return false;
        }
        multiplier = *parsed;
        seedMultiplierText(true);
        return true;
    }
    // +/- controls. The value is clamped to the admissible range, so the buttons
    // can never produce a value the text field would reject.
    void stepMultiplier(int delta) {
        auto const current = static_cast<long long>(multiplier);
        auto const next = current + static_cast<long long>(delta);
        auto const clamped = next < 1 ? 1LL
            : next > static_cast<long long>(structure::material_rules::kMaxMaterialMultiplier)
                ? static_cast<long long>(structure::material_rules::kMaxMaterialMultiplier)
                : next;
        multiplier = static_cast<std::uint64_t>(clamped);
        seedMultiplierText(true);
    }

    void update(std::shared_ptr<structure::detail::MaterialListSnapshot const> const& snapshot) {
        auto const normalized = structure::material_rules::normalizeMaterialMultiplier(multiplier)
            .value_or(1);
        if (cachedSource == snapshot && cachedFilter == filter && cachedMultiplier == normalized) return;
        // A different structure (or a reload of the same path) retires the
        // session work selection; a multiplier change must not.
        if (cachedSource && (!snapshot || cachedSource->scope != snapshot->scope))
            { filter = structure::detail::MaterialFilter::All; search.fill(0); }
        cachedSource = snapshot;
        cachedFilter = filter;
        cachedMultiplier = normalized;
        visible.clear(); summary = {}; knownShortage=0; shortageKinds=0; ++rebuilds;
        if (!snapshot) { cached.reset(); return; }
        cached = normalized == 1
            ? snapshot
            : std::make_shared<structure::detail::MaterialListSnapshot>(
                  structure::material_rules::scaledMaterialSnapshot(*snapshot, normalized));
        summary = structure::detail::summarizeMaterials(*cached);
        for (std::size_t i = 0; i < cached->requirements.size(); ++i) {
            if (cached->matches(i, filter)) visible.push_back(i);
            if (!cached->isIgnored(i)) {
                auto const shortage=cached->shortage(i);
                if(shortage && *shortage>0){++shortageKinds;knownShortage=structure::detail::materialSum(knownShortage,*shortage);}
            }
        }
    }
};
}
