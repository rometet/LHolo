// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Projection edit overlay (LH-03 / LH-04 / LH-05, pure layer).
//
// Design boundary, matching the handoff's "pure policy first" rule:
//
//   * The published `LoadedStructure` is immutable and shared with the render
//     thread, the verifier and Easy Place. Editing therefore never mutates it.
//     Instead this model owns a sparse overlay of edited cells, and every
//     consumer asks the overlay before the base structure.
//   * The model stores an opaque `EditBlockRef` (a `Block const*` in the game,
//     any stable identity in tests). It never dereferences it, so the whole
//     module is engine-free and unit-testable.
//   * A cell whose overlay value is `nullptr` means "air": the cell is removed
//     from the projection. That is distinct from "not edited", which is
//     `std::nullopt`. Conflating the two would make an erased cell fall back to
//     the original block.
//   * Undo/redo is transaction based. A bulk operation is one transaction, so a
//     single undo reverses the whole fill/replace, not one cell of it.
//   * Every operation is bounded: a maximum number of edited cells and a
//     maximum number of retained transactions. Exceeding either refuses the
//     operation instead of silently truncating it, because a half-applied fill
//     is worse than a refused one.
//   * The overlay is bound to one structure generation. A reload, a different
//     file or a world change invalidates it, and a stale edit can never be
//     applied to the new structure.

#pragma once

#include "structure/PlacementTransform.h"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace lholo::structure {

// Opaque block identity. `nullptr` means air.
using EditBlockRef = void const*;

// Base-structure lookup used only for no-op detection. Returning nullopt means
// "the caller cannot tell", in which case an edit is always recorded rather
// than silently dropped.
using EditBaseLookup = std::function<std::optional<EditBlockRef>(Cell)>;

inline constexpr std::size_t kMaxEditedCells = 262144;
inline constexpr std::size_t kMaxEditTransactions = 256;
inline constexpr std::size_t kMaxConnectedSelection = 65536;

struct EditCellKey {
    int x{}, y{}, z{};
    auto operator<=>(EditCellKey const&) const = default;
};

// One reversible cell change. `before` is the overlay value that was present
// before the transaction (nullopt = the cell was not edited).
struct EditCellChange {
    EditCellKey                  cell;
    std::optional<EditBlockRef>  before;
    std::optional<EditBlockRef>  after;
};

struct EditTransaction {
    std::vector<EditCellChange> changes;
    // Human-readable operation name for the UI history list. Not localized
    // here: the caller supplies an already-resolved label.
    std::string label;
};

class ProjectionEditModel {
public:
    // Binds to a structure generation and its local size. Clears all edits and
    // history: an overlay from another structure must never be reused.
    void bind(std::uint64_t generation, Cell size) {
        mGeneration = generation;
        mSize = size;
        mOverlay.clear();
        mUndo.clear();
        mRedo.clear();
        mBound = generation != 0 && size.x > 0 && size.y > 0 && size.z > 0;
    }
    void reset() {
        mGeneration = 0;
        mSize = {};
        mOverlay.clear();
        mUndo.clear();
        mRedo.clear();
        mBound = false;
    }
    [[nodiscard]] bool bound() const noexcept { return mBound; }
    [[nodiscard]] std::uint64_t generation() const noexcept { return mGeneration; }
    [[nodiscard]] Cell size() const noexcept { return mSize; }
    [[nodiscard]] bool contains(Cell local) const noexcept {
        return mBound && local.x >= 0 && local.y >= 0 && local.z >= 0
            && local.x < mSize.x && local.y < mSize.y && local.z < mSize.z;
    }

    // Overlay lookup. `nullopt` = not edited (use the base structure);
    // an engaged optional holding `nullptr` = erased (air).
    [[nodiscard]] std::optional<EditBlockRef> edited(Cell local) const {
        auto const found = mOverlay.find(key(local));
        if (found == mOverlay.end()) return std::nullopt;
        return found->second;
    }
    [[nodiscard]] bool isEdited(Cell local) const { return mOverlay.contains(key(local)); }
    [[nodiscard]] std::size_t editCount() const noexcept { return mOverlay.size(); }
    // Iterates only the edited cells, in ascending XYZ order. Consumers that
    // merge the overlay into a structure must use this instead of scanning the
    // whole volume: a sparse overlay over a large blueprint would otherwise cost
    // O(volume) for a handful of edits.
    template <class Visit>
    void forEachEdited(Visit&& visit) const {
        for (auto const& [cell, value] : mOverlay) {
            visit(Cell{cell.x, cell.y, cell.z}, value);
        }
    }
    [[nodiscard]] bool dirty() const noexcept { return !mOverlay.empty(); }
    [[nodiscard]] bool canUndo() const noexcept { return !mUndo.empty(); }
    [[nodiscard]] bool canRedo() const noexcept { return !mRedo.empty(); }
    [[nodiscard]] std::size_t undoDepth() const noexcept { return mUndo.size(); }
    [[nodiscard]] std::size_t redoDepth() const noexcept { return mRedo.size(); }
    // Label of the transaction that undo() would reverse, if any.
    [[nodiscard]] std::string const* nextUndoLabel() const noexcept {
        return mUndo.empty() ? nullptr : &mUndo.back().label;
    }
    [[nodiscard]] std::string const* nextRedoLabel() const noexcept {
        return mRedo.empty() ? nullptr : &mRedo.back().label;
    }

    // Effective value of a cell: the overlay when edited, otherwise whatever
    // the caller's base lookup returns. `base` may be empty for a model used
    // only as an overlay store.
    [[nodiscard]] EditBlockRef effective(
        Cell local, std::function<EditBlockRef(Cell)> const& base = {}
    ) const {
        if (auto const value = edited(local)) return *value;
        return base ? base(local) : nullptr;
    }

    // Single-cell edit. Returns false when the cell is out of bounds, the value
    // is unchanged, or the edit budget would be exceeded.
    //
    // `base` lets the model recognise a no-op against the *un-edited* structure:
    // erasing a base block is a real edit (it removes the cell), while erasing a
    // cell that is already air is not. Without a base lookup the model cannot
    // tell, so it records the edit instead of guessing.
    bool setCell(
        Cell local, EditBlockRef value, std::string label = {}, EditBaseLookup const& base = {}
    ) {
        if (!contains(local)) return false;
        auto const k = key(local);
        auto const found = mOverlay.find(k);
        std::optional<EditBlockRef> const before =
            found == mOverlay.end() ? std::nullopt : std::optional<EditBlockRef>{found->second};
        if (before && *before == value) return false;
        if (!before) {
            // Not previously edited: compare against the base structure.
            auto const baseValue = base ? base(local) : std::nullopt;
            if (baseValue && *baseValue == value) return false;
            if (baseValue && !*baseValue && value == nullptr) return false;
            if (mOverlay.size() >= kMaxEditedCells) return false;
        } else if (base) {
            // Writing the base value back removes the overlay entry instead of
            // storing a redundant one, so `dirty()` and the edit budget reflect
            // real differences from the published structure.
            auto const baseValue = base(local);
            if (baseValue && *baseValue == value) {
                EditTransaction transaction;
                transaction.label = std::move(label);
                transaction.changes.push_back({k, before, std::nullopt});
                return commit(std::move(transaction));
            }
        }
        EditTransaction transaction;
        transaction.label = std::move(label);
        transaction.changes.push_back({k, before, value});
        return commit(std::move(transaction));
    }
    bool eraseCell(Cell local, std::string label = {}, EditBaseLookup const& base = {}) {
        return setCell(local, nullptr, std::move(label), base);
    }

    // Inclusive-min / exclusive-max box fill. The whole box is validated and
    // budgeted BEFORE any cell changes, so a refused fill leaves no partial
    // edit behind.
    bool fillBox(
        Cell minimum, Cell maximumExclusive, EditBlockRef value, std::string label = {},
        EditBaseLookup const& base = {}
    ) {
        if (!mBound) return false;
        if (maximumExclusive.x <= minimum.x || maximumExclusive.y <= minimum.y
            || maximumExclusive.z <= minimum.z) return false;
        if (minimum.x < 0 || minimum.y < 0 || minimum.z < 0
            || maximumExclusive.x > mSize.x || maximumExclusive.y > mSize.y
            || maximumExclusive.z > mSize.z) return false;
        auto const volume = static_cast<std::uint64_t>(maximumExclusive.x - minimum.x)
            * static_cast<std::uint64_t>(maximumExclusive.y - minimum.y)
            * static_cast<std::uint64_t>(maximumExclusive.z - minimum.z);
        if (volume > kMaxEditedCells) return false;
        EditTransaction transaction;
        transaction.label = std::move(label);
        std::size_t projected = mOverlay.size();
        for (int x = minimum.x; x < maximumExclusive.x; ++x) {
            for (int y = minimum.y; y < maximumExclusive.y; ++y) {
                for (int z = minimum.z; z < maximumExclusive.z; ++z) {
                    EditCellKey const k{x, y, z};
                    auto const found = mOverlay.find(k);
                    std::optional<EditBlockRef> const before =
                        found == mOverlay.end() ? std::nullopt : std::optional<EditBlockRef>{found->second};
                    if (before && *before == value) continue;
                    if (!before) {
                        auto const baseValue = base ? base(Cell{x, y, z}) : std::nullopt;
                        if (baseValue && *baseValue == value) continue;
                        if (baseValue && !*baseValue && value == nullptr) continue;
                        if (projected >= kMaxEditedCells) return false;
                        ++projected;
                    }
                    transaction.changes.push_back({k, before, value});
                }
            }
        }
        if (transaction.changes.empty()) return false;
        return commit(std::move(transaction));
    }

    // Bulk replace over the cells the caller enumerates. `visit` receives each
    // candidate cell and its effective value; returning true includes it. The
    // caller owns the predicate (same type / same state / region), so this model
    // stays engine-free. Refuses as a whole when the budget is exceeded.
    bool replaceWhere(
        std::function<bool(Cell, EditBlockRef)> const& visit,
        EditBlockRef value,
        std::string label = {},
        EditBaseLookup const& base = {}
    ) {
        if (!mBound || !visit) return false;
        EditTransaction transaction;
        transaction.label = std::move(label);
        std::size_t projected = mOverlay.size();
        for (int x = 0; x < mSize.x; ++x) {
            for (int y = 0; y < mSize.y; ++y) {
                for (int z = 0; z < mSize.z; ++z) {
                    Cell const local{x, y, z};
                    if (!visit(local, effective(local))) continue;
                    EditCellKey const k{x, y, z};
                    auto const found = mOverlay.find(k);
                    std::optional<EditBlockRef> const before =
                        found == mOverlay.end() ? std::nullopt : std::optional<EditBlockRef>{found->second};
                    if (before && *before == value) continue;
                    if (!before) {
                        auto const baseValue = base ? base(local) : std::nullopt;
                        if (baseValue && *baseValue == value) continue;
                        if (baseValue && !*baseValue && value == nullptr) continue;
                        if (projected >= kMaxEditedCells) return false;
                        ++projected;
                    }
                    transaction.changes.push_back({k, before, value});
                }
            }
        }
        if (transaction.changes.empty()) return false;
        return commit(std::move(transaction));
    }

    // Flood fill of face-connected cells that satisfy `matches`, starting at
    // `start`. Returns the selected cells (bounded by kMaxConnectedSelection) or
    // nullopt when the start cell does not match or the bound is exceeded. The
    // selection is a value list; applying it is a separate, explicit step.
    [[nodiscard]] std::optional<std::vector<Cell>> connectedRegion(
        Cell start,
        std::function<bool(Cell, EditBlockRef)> const& matches
    ) const {
        if (!contains(start) || !matches) return std::nullopt;
        if (!matches(start, effective(start))) return std::nullopt;
        std::vector<Cell> result;
        std::vector<Cell> pending{start};
        std::map<EditCellKey, bool> seen;
        seen.emplace(key(start), true);
        while (!pending.empty()) {
            auto const current = pending.back();
            pending.pop_back();
            result.push_back(current);
            if (result.size() > kMaxConnectedSelection) return std::nullopt;
            constexpr int offsets[6][3] = {
                {-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}
            };
            for (auto const& offset : offsets) {
                Cell const next{current.x + offset[0], current.y + offset[1], current.z + offset[2]};
                if (!contains(next)) continue;
                if (seen.contains(key(next))) continue;
                if (!matches(next, effective(next))) continue;
                seen.emplace(key(next), true);
                pending.push_back(next);
            }
        }
        return result;
    }

    // Applies an explicit cell selection as one transaction.
    bool applySelection(
        std::vector<Cell> const& cells, EditBlockRef value, std::string label = {},
        EditBaseLookup const& base = {}
    ) {
        if (!mBound || cells.empty()) return false;
        EditTransaction transaction;
        transaction.label = std::move(label);
        std::size_t projected = mOverlay.size();
        for (auto const& local : cells) {
            if (!contains(local)) return false;
            EditCellKey const k{
                static_cast<int>(local.x), static_cast<int>(local.y), static_cast<int>(local.z)};
            auto const found = mOverlay.find(k);
            std::optional<EditBlockRef> const before =
                found == mOverlay.end() ? std::nullopt : std::optional<EditBlockRef>{found->second};
            if (before && *before == value) continue;
            if (!before) {
                auto const baseValue = base ? base(local) : std::nullopt;
                if (baseValue && *baseValue == value) continue;
                if (baseValue && !*baseValue && value == nullptr) continue;
                if (projected >= kMaxEditedCells) return false;
                ++projected;
            }
            transaction.changes.push_back({k, before, value});
        }
        if (transaction.changes.empty()) return false;
        return commit(std::move(transaction));
    }

    bool undo() {
        if (mUndo.empty()) return false;
        auto transaction = std::move(mUndo.back());
        mUndo.pop_back();
        for (auto const& change : transaction.changes) {
            if (change.before) mOverlay[change.cell] = *change.before;
            else mOverlay.erase(change.cell);
        }
        mRedo.push_back(std::move(transaction));
        return true;
    }
    bool redo() {
        if (mRedo.empty()) return false;
        auto transaction = std::move(mRedo.back());
        mRedo.pop_back();
        for (auto const& change : transaction.changes) {
            if (change.after) mOverlay[change.cell] = *change.after;
            else mOverlay.erase(change.cell);
        }
        mUndo.push_back(std::move(transaction));
        return true;
    }
    // Drops the overlay and both stacks without unbinding. Used after the edits
    // have been committed to a saved file.
    void clearEdits() {
        mOverlay.clear();
        mUndo.clear();
        mRedo.clear();
    }

private:
    static EditCellKey key(Cell local) {
        return {static_cast<int>(local.x), static_cast<int>(local.y), static_cast<int>(local.z)};
    }
    bool commit(EditTransaction transaction) {
        if (transaction.changes.empty()) return false;
        // A new edit invalidates the redo branch, exactly like a text editor.
        mRedo.clear();
        for (auto const& change : transaction.changes) {
            if (change.after) mOverlay[change.cell] = *change.after;
            else mOverlay.erase(change.cell);
        }
        mUndo.push_back(std::move(transaction));
        if (mUndo.size() > kMaxEditTransactions) mUndo.erase(mUndo.begin());
        return true;
    }

    std::map<EditCellKey, EditBlockRef> mOverlay;
    std::vector<EditTransaction>        mUndo, mRedo;
    std::uint64_t                       mGeneration{};
    Cell                                mSize{};
    bool                                mBound{};
};

} // namespace lholo::structure
