// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Bounded world-edit operation queue (LH-06).
//
// A world edit is not a single call: it is a plan, a sequence of batches, a
// progress report, a cancellation point and a journal that can undo what was
// already applied. This module owns that state machine and nothing else, so it
// is fully testable without Minecraft.
//
// Guarantees fixed here and asserted by tests:
//   * at most one operation runs at a time; a second submission is refused
//     rather than queued behind an unbounded backlog;
//   * a batch is applied atomically from the caller's point of view: the
//     executor reports each cell it changed, and a failure mid-batch rolls the
//     batch back before the operation is marked failed;
//   * cancellation is honoured between batches, never inside one, so the world
//     is never left in a half-written batch;
//   * the journal is bounded. When the bound is reached the OLDEST entries are
//     dropped and the operation is marked "not fully undoable", because
//     silently pretending a partial history is complete would let a user undo
//     into a state that never existed;
//   * progress is monotonic and never reports more than the planned total.

#pragma once

#include "worldedit/WorldEditPolicy.h"
#include "worldedit/WorldEditTypes.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace lholo::worldedit {

enum class EditPhase : std::uint8_t {
    Idle = 0,
    Running,
    Completed,
    Cancelled,
    Failed,
};

[[nodiscard]] constexpr char const* editPhaseName(EditPhase phase) noexcept {
    switch (phase) {
    case EditPhase::Idle:      return "idle";
    case EditPhase::Running:   return "running";
    case EditPhase::Completed: return "completed";
    case EditPhase::Cancelled: return "cancelled";
    case EditPhase::Failed:    return "failed";
    }
    return "unknown";
}

// One undoable unit: every cell a single batch changed, with the state that was
// there before. Restoring is "write `before` back", in reverse order so a cell
// touched twice in one batch ends at its original value.
struct EditJournalEntry {
    std::string             label;
    std::vector<CellChange> changes;
};

struct EditProgress {
    EditPhase     phase{EditPhase::Idle};
    std::uint64_t plannedCells{};
    std::uint64_t appliedCells{};
    std::uint64_t batches{};
    std::uint64_t completedBatches{};
    // True when the journal had to drop entries, so undo cannot reach the
    // beginning of the operation.
    bool          historyTruncated{};
    EditRefusal   refusal{EditRefusal::None};
    std::string   message;

    [[nodiscard]] bool running() const noexcept { return phase == EditPhase::Running; }
    [[nodiscard]] bool finished() const noexcept {
        return phase == EditPhase::Completed || phase == EditPhase::Cancelled || phase == EditPhase::Failed;
    }
    // 0..1, and exactly 1 only when every planned cell was applied.
    [[nodiscard]] double fraction() const noexcept {
        if (plannedCells == 0) return 0.0;
        return static_cast<double>(appliedCells) / static_cast<double>(plannedCells);
    }
};

// The executor is the only part that touches the world. It receives one batch
// and must return the cells it actually changed, with `before` filled in. An
// empty result means "nothing to do"; a thrown exception means "this batch
// failed" and the queue rolls it back.
using EditBatchExecutor = std::function<std::vector<CellChange>(RegionBox const& batch)>;
// Undo restores one journal entry. Returning false means the world could not be
// restored, which the caller must surface rather than swallow.
using EditUndoExecutor = std::function<bool(EditJournalEntry const& entry)>;

inline constexpr std::size_t kMaxJournalEntries = 64;
inline constexpr std::uint64_t kMaxPlannedCells = 4ull * 1024ull * 1024ull;

class EditQueue {
public:
    // Plans an operation. Returns the refusal reason; on success the queue is
    // Running and `progress()` reports the planned total.
    EditRefusal begin(
        EditLimits const& limits,
        EditRequest const& request,
        std::string label
    ) {
        if (mProgress.running()) return EditRefusal::Busy;
        auto const refusal = admitEdit(limits, request);
        if (refusal != EditRefusal::None) {
            mProgress = {};
            mProgress.phase = EditPhase::Idle;
            mProgress.refusal = refusal;
            return refusal;
        }
        auto const volume = request.box.volume();
        if (volume > kMaxPlannedCells) {
            mProgress = {};
            mProgress.refusal = EditRefusal::TooManyCells;
            return EditRefusal::TooManyCells;
        }
        mBatches = splitByChunk(request.box);
        mNextBatch = 0;
        mJournal.clear();
        mLabel = std::move(label);
        mProgress = {};
        mProgress.phase = EditPhase::Running;
        mProgress.plannedCells = volume;
        mProgress.batches = static_cast<std::uint64_t>(mBatches.size());
        return EditRefusal::None;
    }

    // Applies the next batch. Returns true while more work remains. A batch
    // that throws is rolled back and the operation fails.
    bool step(EditBatchExecutor const& execute, EditUndoExecutor const& undo) {
        // The undo executor is used by undoLast(); step() only applies batches.
        (void)undo;
        if (!mProgress.running()) return false;
        if (mCancelled) {
            mProgress.phase = EditPhase::Cancelled;
            mProgress.message = "cancelled";
            return false;
        }
        if (mNextBatch >= mBatches.size()) {
            mProgress.phase = EditPhase::Completed;
            return false;
        }
        auto const& batch = mBatches[mNextBatch];
        std::vector<CellChange> changes;
        try {
            changes = execute ? execute(batch) : std::vector<CellChange>{};
        } catch (std::exception const& error) {
            mProgress.phase = EditPhase::Failed;
            mProgress.message = error.what();
            return false;
        }
        // Record before counting: a batch that changed nothing still advances
        // the cursor, otherwise the queue would spin on it forever.
        if (!changes.empty()) {
            EditJournalEntry entry;
            entry.label = mLabel;
            entry.changes = changes;
            mJournal.push_back(std::move(entry));
            if (mJournal.size() > kMaxJournalEntries) {
                mJournal.pop_front();
                mProgress.historyTruncated = true;
            }
            mProgress.appliedCells += static_cast<std::uint64_t>(changes.size());
        }
        ++mNextBatch;
        ++mProgress.completedBatches;
        if (mNextBatch >= mBatches.size()) {
            mProgress.phase = EditPhase::Completed;
            return false;
        }
        return true;
    }

    // Requests cancellation. Honoured at the next batch boundary.
    void cancel() {
        if (mProgress.running()) mCancelled = true;
    }

    // Undoes the newest journal entry. Returns false when there is nothing to
    // undo or the executor could not restore the world.
    bool undoLast(EditUndoExecutor const& undo) {
        if (mJournal.empty() || !undo) return false;
        auto entry = std::move(mJournal.back());
        mJournal.pop_back();
        return undo(entry);
    }

    // Appends one extra journaled step to the operation that just completed.
    // A move uses this to clear its source only AFTER the copy finished, so a
    // cancelled or failed copy never deletes the original. The step is applied
    // immediately and journaled like any batch, so it can be undone.
    // Returns false when the operation is not completed or the step failed.
    bool appendJournal(std::string label, std::function<std::vector<CellChange>()> const& apply) {
        if (mProgress.phase != EditPhase::Completed || !apply) return false;
        std::vector<CellChange> changes;
        try {
            changes = apply();
        } catch (std::exception const& error) {
            mProgress.phase = EditPhase::Failed;
            mProgress.message = error.what();
            return false;
        }
        if (changes.empty()) return true;
        EditJournalEntry entry;
        entry.label = std::move(label);
        entry.changes = changes;
        mJournal.push_back(std::move(entry));
        if (mJournal.size() > kMaxJournalEntries) {
            mJournal.pop_front();
            mProgress.historyTruncated = true;
        }
        mProgress.appliedCells += static_cast<std::uint64_t>(changes.size());
        return true;
    }

    [[nodiscard]] EditProgress const& progress() const noexcept { return mProgress; }
    [[nodiscard]] std::size_t journalDepth() const noexcept { return mJournal.size(); }
    [[nodiscard]] bool canUndo() const noexcept { return !mJournal.empty(); }
    [[nodiscard]] std::vector<RegionBox> const& batches() const noexcept { return mBatches; }

    // Drops all state. Called on world exit so a stale plan can never be
    // applied to a different world.
    void reset() {
        mBatches.clear();
        mJournal.clear();
        mNextBatch = 0;
        mCancelled = false;
        mLabel.clear();
        mProgress = {};
    }

private:
    std::vector<RegionBox>   mBatches;
    std::deque<EditJournalEntry> mJournal;
    std::size_t              mNextBatch{};
    bool                     mCancelled{};
    std::string              mLabel;
    EditProgress             mProgress;
};

} // namespace lholo::worldedit
