// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

#pragma once

#include "structure/LayerDisplayTypes.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class Block;

namespace lholo::structure {
struct LoadedStructure;
}

namespace lholo::projection {

struct BuildProgress {
    std::uint64_t placed{};
    std::uint64_t total{};
    std::uint64_t visiblePlaced{};
    std::uint64_t visibleTotal{};
    std::uint64_t wrongType{};
    std::uint64_t wrongState{};
    std::uint64_t extra{};
};

// Stable public contract for consumers deriving data from projection progress.
// The session mutex and mutable ProjectionState remain private to projection.
struct MaterialProgressKey {
    std::uint64_t structureGeneration{};
    std::uint64_t activationGeneration{};
    std::uint64_t progressRevision{};
    structure::LayerDisplayMode layerDisplayMode{structure::LayerDisplayMode::All};
    int           displayLayer{};
    structure::LayerAxis        layerAxis{structure::LayerAxis::Y};
    int rotation{}, mirror{};
    int offsetX{}, offsetY{}, offsetZ{};

    bool operator==(MaterialProgressKey const&) const = default;
};

struct MaterialProgressChange {
    std::uint64_t revision{};
    std::size_t index{};
    unsigned char before{};
    unsigned char after{};
};

// Bound retained per-cell material changes independently of structure size.
// 8192 changes is roughly 196 KiB and forces a full baseline only when a HUD
// consumer is older than the retained window.
inline constexpr std::size_t kMaterialProgressHistoryLimit = 8192;

// Append a change while keeping the history bounded. When the window is full
// the oldest entries are dropped and the base revision advances so a consumer
// older than this point must request a full baseline.
inline void recordMaterialProgressChange(
    std::vector<MaterialProgressChange>& history,
    std::uint64_t&                       baseRevision,
    std::uint64_t                        revision,
    MaterialProgressChange               change,
    std::size_t                          limit = kMaterialProgressHistoryLimit
) noexcept {
    if (limit == 0) {
        history.clear();
        baseRevision = revision;
        return;
    }
    try {
        if (history.size() >= limit) {
            history.clear();
            baseRevision = revision == 0 ? 0 : revision - 1;
        }
        history.push_back(change);
    } catch (...) {
        // The mask/revision have already advanced. Drop the window and move the
        // base to this revision so any prior consumer is forced to a full
        // baseline instead of applying a delta that misses this change.
        history.clear();
        baseRevision = revision;
    }
}

inline void resetMaterialProgressHistory(
    std::vector<MaterialProgressChange>& history,
    std::uint64_t&                       baseRevision,
    std::uint64_t                        revision
) noexcept {
    history.clear();
    baseRevision = revision;
}

// An empty vector is a valid delta when only correctness changed. Missing
// history instead requires a full material-presence baseline.
[[nodiscard]] inline std::optional<std::vector<MaterialProgressChange>> materialChangesSince(
    std::span<MaterialProgressChange const> history,
    std::uint64_t baseRevision, std::uint64_t previousRevision, std::uint64_t currentRevision
) {
    if (previousRevision < baseRevision || previousRevision > currentRevision)
        return std::nullopt;
    std::vector<MaterialProgressChange> changes;
    for (auto const& change : history) {
        if (change.revision > previousRevision && change.revision <= currentRevision)
            changes.push_back(change);
    }
    return changes;
}

// Snapshots share pages. Under the projection lock a correction detaches
// only the affected page. The worker flattens the snapshot for its ledger.
class MaterialPresence {
    using Page=std::array<unsigned char,4096>;
    std::size_t count{};
    std::vector<std::shared_ptr<Page>> pages;
public:
    explicit MaterialPresence(std::size_t size=0):count(size),pages((size+4095)/4096){}
    std::size_t size() const {return count;}
    unsigned char at(std::size_t i) const {
        auto const& page=pages.at(i/4096);
        return page?(*page)[i%4096]:0;
    }
    void set(std::size_t i,unsigned char value){
        auto& page=pages.at(i/4096);
        if(!page)page=std::make_shared<Page>();
        else if(page.use_count()>1)page=std::make_shared<Page>(*page);
        (*page)[i%4096]=value;
    }
    std::vector<unsigned char> flatten() const {
        std::vector<unsigned char> result(count);
        for(std::size_t i=0;i<pages.size();++i)if(pages[i])
            std::copy_n(pages[i]->begin(),std::min(count-i*4096,pages[i]->size()),result.begin()+i*4096);
        return result;
    }
};

struct MaterialProgressSnapshot {
    MaterialProgressKey                         key;
    std::shared_ptr<structure::LoadedStructure const> structure;
    // A full baseline is captured only when the caller has no usable prior key
    // or the bounded change history no longer covers it.
    // Full baselines share the immutable projection buffer. The material
    // worker makes its own mutable copy outside the projection state lock.
    std::shared_ptr<MaterialPresence const> materialTypePresent;
    std::vector<MaterialProgressChange>         changes;
    bool                                        incremental{};
};

// Value-only copy of the active renderer anchor. Published when a projection is
// activated and retired when it is released, so a consumer can prove that the
// anchor belongs to the generation it is about to republish (projection edit).
struct LiveProjectionAnchor {
    int           x{};
    int           y{};
    int           z{};
    std::uint64_t structureGeneration{};
};

// Easy-place support: one locked lookup of the projected virtual world.
struct ProjectionQuery {
    Block const* block; // nullptr for non-placeable or hidden projection cells
    bool         missing;
};

// Range-place support: a missing projection cell and its expected block.
struct RangeCandidate {
    int          x;
    int          y;
    int          z;
    Block const* block;
};

// A real solid block was removed from a cell owned by the active projection.
// `destroyedAt` uses the same monotonic Windows uptime clock as placement
// throttling, so the placement layer can apply policy without projection
// depending on it.
struct BrokenProjectionCell {
    int           x;
    int           y;
    int           z;
    std::uint64_t destroyedAt;
};

} // namespace lholo::projection
