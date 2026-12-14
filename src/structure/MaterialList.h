#pragma once
#include "i18n/Message.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace lholo::structure::detail {
struct MaterialRequirement {
    std::string displayName;
    std::optional<i18n::TextKey> nameKey;
    std::string typeName;
    std::string itemId;
    std::uint64_t count{};
    int stackSize{64};
    // The tracker carries its existing aggregation key into the UI. Display
    // names are never identities. Body/liquid domains and resolved items stay distinct.
    std::string key;
    std::uint64_t placed{}, unknown{};
    bool progressKnown{}, autoGrab{true};
    int itemAux{};
    bool sourceCells{}; // fluid locations, not consumable inventory items
    std::uint64_t remaining() const { return count - std::min(count, placed); }
    std::uint64_t confirmedRemaining() const { return remaining() - std::min(remaining(), unknown); }
};
struct MaterialListScope {
    std::uint64_t generation{}, token{};
    bool operator==(MaterialListScope const&) const = default;
};
enum class MaterialFilter : int { All, Shortage, Ignored, Remaining };
struct MaterialListSnapshot {
    MaterialListScope scope;
    std::uint64_t revision{};
    std::string source;
    std::vector<MaterialRequirement> requirements;
    std::vector<std::optional<int>> available;
    std::set<std::string> ignored;
    bool liveProgress{}, visibleScope{};
    bool isIgnored(std::size_t index) const {
        auto const& key = requirements[index].key;
        return !key.empty() && ignored.contains(key);
    }
    std::optional<std::uint64_t> shortage(std::size_t index) const {
        if (requirements[index].sourceCells) return requirements[index].remaining();
        if (index >= available.size() || !available[index]) return std::nullopt;
        auto const count = static_cast<std::uint64_t>(std::max(0, *available[index]));
        auto const remaining = requirements[index].remaining();
        return remaining > count ? remaining - count : 0;
    }
    bool matches(std::size_t index, MaterialFilter filter) const {
        if (filter == MaterialFilter::Ignored) return isIgnored(index);
        if (filter == MaterialFilter::Remaining) return !isIgnored(index) && requirements[index].remaining() > 0;
        if (filter == MaterialFilter::Shortage) return !isIgnored(index) && shortage(index).value_or(0) > 0;
        return true;
    }
};
inline std::uint64_t materialSum(std::uint64_t a, std::uint64_t b) {
    auto const maximum = std::numeric_limits<std::uint64_t>::max();
    return b > maximum - a ? maximum : a + b;
}
struct MaterialListSummary {
    std::uint64_t original{}, working{}, excluded{};
    std::uint64_t placed{}, remaining{}, unconfirmed{};
    std::size_t excludedKinds{}, unknownKinds{};
};
inline MaterialListSummary summarizeMaterials(MaterialListSnapshot const& snapshot) {
    MaterialListSummary result;
    for (std::size_t index = 0; index < snapshot.requirements.size(); ++index) {
        auto const count = snapshot.requirements[index].count;
        result.original = materialSum(result.original, count);
        if (snapshot.isIgnored(index)) {
            result.excluded = materialSum(result.excluded, count); ++result.excludedKinds;
        } else {
            result.working = materialSum(result.working, count);
            auto const& row=snapshot.requirements[index];
            result.placed=materialSum(result.placed,row.placed);
            result.remaining=materialSum(result.remaining,row.remaining());
            result.unconfirmed=materialSum(result.unconfirmed,row.unknown);
        }
        if (!snapshot.shortage(index)) ++result.unknownKinds;
    }
    return result;
}
} // namespace lholo::structure::detail
