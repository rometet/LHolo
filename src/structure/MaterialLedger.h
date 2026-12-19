#pragma once

#include "structure/MaterialList.h"
#include "structure/MaterialObservation.h"
#include "structure/PlacementTransform.h"
#include "structure/StructureLoader.h"
#include "projection/ProjectionTypes.h"
#include "structure/LayerDisplayTypes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lholo::structure::detail::material {

using Key = lholo::projection::MaterialProgressKey;
using Input = lholo::projection::MaterialProgressSnapshot;

struct Definition {
    std::size_t bucket{};
    unsigned quantity{};
    std::array<int, 3> partner{};
    bool paired{}, secondary{};
    std::string family;
};
struct Palette {
    std::shared_ptr<LoadedStructure const> source;
    std::unordered_map<Block const*, Definition> definitions;
    std::vector<MaterialRequirement> rows;
};
struct ScopeCounts {
    std::vector<MaterialUnits> rows;
};
struct Ledger {
    Key key{};
    bool live{};
    std::shared_ptr<Palette const> palette;
    ScopeCounts whole, visible;
    std::vector<std::uint8_t> observations;
    // Only multi-cell objects need an explicit relationship.
    std::unordered_map<std::size_t, std::size_t> partners;
};

inline bool currentProgress(Ledger const& ledger, std::optional<Key> const& key) {
    return ledger.live && key && ledger.key==*key;
}
// Incremental replay crosses revisions, publication requires an exact key.
inline bool sameScope(Key const& a, Key const& b) {
    auto copy = a;
    copy.progressRevision = b.progressRevision;
    return copy == b;
}
inline Definition const* definition(Palette const& palette, Block const* block) {
    auto it = palette.definitions.find(block);
    return it == palette.definitions.end() ? nullptr : &it->second;
}
inline bool visibleCell(Ledger const& ledger, StructureBlock const& entry) {
    if (!ledger.live) return true;
    auto const& source = *ledger.palette->source;
    auto layer = layerOf({{source.sizeX, source.sizeY, source.sizeZ}, {},
        ledger.key.rotation, ledger.key.mirror}, {entry.x, entry.y, entry.z}, ledger.key.layerAxis);
    return lholo::projection::detail::isLayerVisible(layer, ledger.key.layerDisplayMode,
        ledger.key.displayLayer, entry.materialIndex, entry.liquidMaterialIndex, ledger.key.layerAxis);
}
inline void accumulate(Ledger& ledger, std::size_t index, bool add, bool body = true, bool liquid = true) {
    auto const& cells = ledger.palette->source->renderBlocks;
    auto entry = cells[index];
    auto apply = [&](Definition const* def, MaterialUnits value, bool visible) {
        if (!def || !def->quantity) return;
        auto update = [&](ScopeCounts& counts) {
            auto& row = counts.rows[def->bucket];
            if (add) addUnits(row, value);
            else if (!subtractUnits(row, value)) throw std::runtime_error("material ledger delta mismatch");
        };
        update(ledger.whole);
        if (visible) update(ledger.visible);
    };
    if (body) if (auto def = definition(*ledger.palette, entry.block); def && def->quantity) {
        auto it = ledger.partners.find(index);
        if (it == ledger.partners.end())
            apply(def, observedUnits(def->quantity, ledger.observations[index], false), visibleCell(ledger, entry));
        else {
            auto peer = it->second;
            if (index == materialPairOwner(index, peer, def->secondary))
                apply(def, pairedUnits(ledger.observations[index], ledger.observations[peer]),
                    visibleCell(ledger, entry) || visibleCell(ledger, cells[peer]));
        }
    }
    if (liquid) if (auto def = definition(*ledger.palette, entry.liquid); def && def->quantity)
        apply(def, observedUnits(def->quantity, ledger.observations[index], true), visibleCell(ledger, entry));
}

// Pure ledger construction is shared by the native tracker and offline bench.
// PaletteBuilder and all native Block/registry access remain on the game thread.
inline Ledger buildLedger(std::shared_ptr<Palette const> palette, std::optional<Input> input,
    std::optional<Ledger> old) {
    if (input && input->incremental && old && old->palette == palette && sameScope(old->key, input->key)) {
        auto ledger = std::move(*old);
        auto const& cells = palette->source->renderBlocks;
        for (auto const& change : input->changes) {
            if (change.index >= cells.size() || ledger.observations[change.index] != change.before)
                throw std::runtime_error("material observation history mismatch");
            auto pair = ledger.partners.find(change.index);
            auto owner = change.index;
            if (pair != ledger.partners.end()) {
                auto const* def = definition(*palette, cells[change.index].block);
                owner = materialPairOwner(change.index, pair->second, def->secondary);
            }
            accumulate(ledger, owner, false, true, false);
            accumulate(ledger, change.index, false, false, true);
            ledger.observations[change.index] = change.after;
            accumulate(ledger, owner, true, true, false);
            accumulate(ledger, change.index, true, false, true);
        }
        ledger.key = input->key;
        return ledger;
    }
    Ledger ledger;
    ledger.palette = std::move(palette);
    ledger.live = input.has_value();
    if (input) ledger.key = input->key;
    auto const& cells = ledger.palette->source->renderBlocks;
    ledger.observations = input
        ? (input->materialTypePresent
            ? input->materialTypePresent->flatten()
            : std::vector<std::uint8_t>{})
        : std::vector<std::uint8_t>(cells.size(), 0);
    if (ledger.observations.size() != cells.size()) throw std::runtime_error("material observation size mismatch");
    ledger.whole.rows.resize(ledger.palette->rows.size());
    ledger.visible.rows.resize(ledger.palette->rows.size());
    for (std::size_t i = 0; i < cells.size(); ++i) {
        auto entry = cells[i];
        auto def = definition(*ledger.palette, entry.block);
        if (!def || !def->quantity || !def->paired || ledger.partners.contains(i)) continue;
        auto peer = cells.find(entry.x + def->partner[0], entry.y + def->partner[1], entry.z + def->partner[2]);
        if (!peer || *peer == i || ledger.partners.contains(*peer)) continue;
        auto other = definition(*ledger.palette, cells[*peer].block);
        if (!other || !other->paired || !other->quantity) continue;
        if (materialPairMatches(def->family, other->family, def->partner, other->partner,
            def->secondary, other->secondary, def->bucket, other->bucket)) {
            ledger.partners.emplace(i, *peer);
            ledger.partners.emplace(*peer, i);
        }
    }
    for (std::size_t i = 0; i < cells.size(); ++i) accumulate(ledger, i, true);
    return ledger;
}

inline bool currentLedgerResult(Ledger const& result, std::shared_ptr<Palette const> const& palette) noexcept {
    return result.palette == palette;
}

} // namespace lholo::structure::detail::material
