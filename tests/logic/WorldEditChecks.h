// LHolo - world-edit policy and queue regression checks (LH-06).
//
// These are the checks that matter most for a feature that rewrites real
// blocks: every refusal path, the batch split, cancellation, rollback and the
// bounded journal. All engine-free, so they run without Minecraft.
#pragma once

#include "worldedit/WorldEditPolicy.h"
#include "worldedit/WorldEditQueue.h"
#include "worldedit/WorldEditPattern.h"
#include "worldedit/WorldEditPaste.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace lholo::tests {

template <typename Check>
void runWorldEditChecks(Check check) {
    using namespace worldedit;

    auto expect = [&](bool ok, char const* message) {
        if (!ok) std::fprintf(stderr, "WorldEditChecks: %s\n", message);
        check(ok);
    };

    // ---- box arithmetic -----------------------------------------------------
    RegionBox box{{0, 0, 0}, {2, 3, 4}};
    expect(box.valid(), "a positive box is valid");
    expect(box.volume() == 24, "volume is the product of the extents");
    expect(box.contains({0, 0, 0}) && box.contains({1, 2, 3}), "the minimum corner is inside");
    expect(!box.contains({2, 0, 0}) && !box.contains({0, 3, 0}) && !box.contains({0, 0, 4}),
        "the maximum corner is exclusive");
    expect(!box.contains({-1, 0, 0}), "a negative coordinate is outside");
    expect(!RegionBox{{0, 0, 0}, {0, 1, 1}}.valid(), "a zero-extent box is invalid");
    expect(!RegionBox{{1, 0, 0}, {0, 1, 1}}.valid(), "an inverted box is invalid");
    expect(RegionBox{{0, 0, 0}, {0, 1, 1}}.volume() == 0, "an invalid box has no volume");
    // Negative world coordinates are ordinary.
    RegionBox negative{{-17, -64, -3}, {-15, -62, -1}};
    expect(negative.valid() && negative.volume() == 8, "a negative-origin box is valid");
    expect(negative.contains({-17, -64, -3}) && negative.contains({-16, -63, -2}),
        "negative cells are inside");
    // Overlap is half-open on both sides.
    expect(box.overlaps({{1, 1, 1}, {3, 3, 3}}), "overlapping boxes are detected");
    expect(!box.overlaps({{2, 0, 0}, {4, 3, 4}}), "touching boxes do not overlap");
    expect(!box.overlaps({{5, 5, 5}, {6, 6, 6}}), "disjoint boxes do not overlap");

    // ---- admission ----------------------------------------------------------
    EditLimits limits;
    limits.enabled = true;
    limits.requireOperator = true;
    limits.maxCells = 1000;
    limits.maxExtent = 100;

    EditRequest request;
    request.role = EditRole::Member;
    request.isOperator = true;
    request.box = {{0, 0, 0}, {4, 4, 4}};
    request.actorKey = "actor-a";
    request.targetOwnerKey = "actor-a";
    expect(admitEdit(limits, request) == EditRefusal::None, "an authorized request is admitted");

    // Editing is off unless explicitly enabled.
    {
        auto off = limits;
        off.enabled = false;
        expect(admitEdit(off, request) == EditRefusal::Disabled, "a disabled server refuses every edit");
    }
    // A viewer may never edit, even with operator status.
    {
        auto viewer = request;
        viewer.role = EditRole::Viewer;
        expect(admitEdit(limits, viewer) == EditRefusal::NotPermitted, "a viewer is refused");
    }
    // Operator requirement is configurable.
    {
        auto noOperator = request;
        noOperator.isOperator = false;
        expect(admitEdit(limits, noOperator) == EditRefusal::OperatorRequired,
            "a non-operator is refused when the config requires it");
        auto relaxed = limits;
        relaxed.requireOperator = false;
        expect(admitEdit(relaxed, noOperator) == EditRefusal::None,
            "a non-operator is admitted when the config does not require it");
    }
    // An admin bypasses the ownership rule but not the other rules.
    {
        auto admin = request;
        admin.role = EditRole::Admin;
        admin.targetOwnerKey = "someone-else";
        expect(admitEdit(limits, admin) == EditRefusal::None, "an admin may edit another owner's region");
        auto member = request;
        member.targetOwnerKey = "someone-else";
        expect(admitEdit(limits, member) == EditRefusal::NotOwner,
            "a member may not edit another owner's region");
        auto unowned = request;
        unowned.targetOwnerKey.clear();
        expect(admitEdit(limits, unowned) == EditRefusal::None, "an unowned region is editable");
    }
    // Busy and unresolved-pattern are distinct refusals.
    {
        auto busy = request;
        busy.operationRunning = true;
        expect(admitEdit(limits, busy) == EditRefusal::Busy, "a running operation refuses a second one");
        auto unresolved = request;
        unresolved.patternResolved = false;
        expect(admitEdit(limits, unresolved) == EditRefusal::InvalidPattern,
            "an unresolved pattern is refused");
    }
    // Empty selection.
    {
        auto empty = request;
        empty.box = {{0, 0, 0}, {0, 0, 0}};
        expect(admitEdit(limits, empty) == EditRefusal::EmptySelection, "an empty selection is refused");
    }
    // Cell budget.
    {
        auto big = request;
        big.box = {{0, 0, 0}, {11, 11, 11}}; // 1331 > 1000
        expect(admitEdit(limits, big) == EditRefusal::TooManyCells, "a box over the cell budget is refused");
        auto atLimit = request;
        atLimit.box = {{0, 0, 0}, {10, 10, 10}}; // exactly 1000
        expect(admitEdit(limits, atLimit) == EditRefusal::None, "a box exactly at the cell budget is admitted");
    }
    // Extent budget catches a long thin selection the volume check would pass.
    {
        auto thin = request;
        thin.box = {{0, 0, 0}, {1, 1, 500}}; // 500 cells, extent 500 > 100
        expect(admitEdit(limits, thin) == EditRefusal::TooWide,
            "a long thin selection is refused by the extent budget");
    }
    // World bounds.
    {
        auto bounded = limits;
        bounded.worldBounds = RegionBox{{-100, -64, -100}, {100, 320, 100}};
        expect(admitEdit(bounded, request) == EditRefusal::None, "a box inside the world bounds is admitted");
        auto outside = request;
        outside.box = {{-200, 0, 0}, {-190, 4, 4}};
        expect(admitEdit(bounded, outside) == EditRefusal::OutsideWorldBounds,
            "a box outside the world bounds is refused");
        auto straddle = request;
        straddle.box = {{95, 0, 0}, {105, 4, 4}};
        expect(admitEdit(bounded, straddle) == EditRefusal::OutsideWorldBounds,
            "a box straddling the world bound is refused");
    }
    // Every refusal has a distinct, non-empty name.
    {
        std::vector<std::string> names;
        for (auto value : {EditRefusal::None, EditRefusal::Disabled, EditRefusal::NotPermitted,
                 EditRefusal::OperatorRequired, EditRefusal::OutsideWorldBounds,
                 EditRefusal::EmptySelection, EditRefusal::TooManyCells, EditRefusal::TooWide,
                 EditRefusal::NotOwner, EditRefusal::Busy, EditRefusal::InvalidPattern}) {
            auto const* name = editRefusalName(value);
            expect(name && *name, "every refusal has a name");
            names.emplace_back(name);
        }
        for (std::size_t i = 0; i < names.size(); ++i)
            for (std::size_t j = i + 1; j < names.size(); ++j)
                expect(names[i] != names[j], "refusal names are distinct");
    }

    // ---- chunk split --------------------------------------------------------
    {
        auto const parts = splitByChunk({{0, 0, 0}, {32, 16, 16}});
        expect(parts.size() == 2, "a 32-wide box splits into two chunk columns");
        expect(parts[0] == (RegionBox{{0, 0, 0}, {16, 16, 16}}), "the first part is the first chunk");
        expect(parts[1] == (RegionBox{{16, 0, 0}, {32, 16, 16}}), "the second part is the second chunk");
        // The union is exact: no overlap, no gap, and the volumes add up.
        std::uint64_t total = 0;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            total += parts[i].volume();
            for (std::size_t j = i + 1; j < parts.size(); ++j)
                expect(!parts[i].overlaps(parts[j]), "split parts never overlap");
        }
        expect(total == 32ull * 16 * 16, "split parts cover the whole box exactly");
    }
    // A box that is already inside one chunk stays one part.
    expect(splitByChunk({{1, 2, 3}, {4, 5, 6}}).size() == 1, "a sub-chunk box is one part");
    // Negative coordinates align to the same chunk grid as the game.
    {
        auto const parts = splitByChunk({{-17, 0, 0}, {-15, 1, 1}});
        expect(parts.size() == 2, "a box crossing the -16 boundary splits");
        expect(parts[0].min.x == -17 && parts[0].max.x == -16, "the first part ends at the boundary");
        expect(parts[1].min.x == -16 && parts[1].max.x == -15, "the second part starts at the boundary");
    }
    // An invalid box yields no parts rather than a bogus one.
    expect(splitByChunk({{0, 0, 0}, {0, 0, 0}}).empty(), "an invalid box splits into nothing");
    expect(splitByChunk({{0, 0, 0}, {1, 1, 1}}, 0).empty(), "a zero chunk size yields nothing");

    // ---- queue --------------------------------------------------------------
    // The queue tests use their own limits: the admission limits above are
    // deliberately tiny (1000 cells) to exercise the refusal paths, while the
    // queue needs room for a multi-batch plan.
    EditLimits queueLimits;
    queueLimits.enabled = true;
    queueLimits.requireOperator = true;
    queueLimits.maxCells = 100000;
    queueLimits.maxExtent = 2000;

    EditQueue queue;
    expect(queue.progress().phase == EditPhase::Idle, "a fresh queue is idle");
    expect(!queue.canUndo(), "a fresh queue has no history");

    // A refused plan leaves the queue idle with the reason recorded.
    {
        auto off = queueLimits;
        off.enabled = false;
        expect(queue.begin(off, request, "fill") == EditRefusal::Disabled, "a refused plan reports the reason");
        expect(queue.progress().phase == EditPhase::Idle, "a refused plan leaves the queue idle");
        expect(queue.progress().refusal == EditRefusal::Disabled, "the refusal is retained for the UI");
    }

    // A successful plan reports the planned total and the batch count.
    auto plan = request;
    plan.box = {{0, 0, 0}, {32, 16, 16}};
    expect(queue.begin(queueLimits, plan, "fill stone") == EditRefusal::None, "a valid plan starts");
    expect(queue.progress().running(), "the queue is running after a plan");
    expect(queue.progress().plannedCells == 32ull * 16 * 16, "the planned cell count is the box volume");
    expect(queue.progress().batches == 2, "the plan is split into chunk batches");
    expect(queue.progress().fraction() == 0.0, "no work is reported before the first batch");

    // A second plan is refused while one is running.
    expect(queue.begin(queueLimits, plan, "second") == EditRefusal::Busy,
        "a second plan is refused while running");

    // Step through the batches, recording what the executor was asked to do.
    std::vector<RegionBox> executed;
    auto executor = [&](RegionBox const& batch) {
        executed.push_back(batch);
        std::vector<CellChange> changes;
        // Report one change per cell so the applied count is meaningful.
        for (int x = batch.min.x; x < batch.max.x; ++x)
            for (int y = batch.min.y; y < batch.max.y; ++y)
                for (int z = batch.min.z; z < batch.max.z; ++z) {
                    CellChange change;
                    change.pos = {x, y, z};
                    change.after = {"minecraft:stone", {}};
                    change.before = {"minecraft:air", {}};
                    changes.push_back(std::move(change));
                }
        return changes;
    };
    auto undo = [](EditJournalEntry const&) { return true; };
    expect(queue.step(executor, undo), "the first batch reports more work");
    expect(executed.size() == 1, "the executor saw exactly one batch");
    expect(queue.progress().appliedCells == 16ull * 16 * 16, "the first batch applied its cells");
    expect(queue.progress().fraction() > 0.0 && queue.progress().fraction() < 1.0,
        "progress is partial after one of two batches");
    expect(queue.canUndo(), "an applied batch is undoable");
    expect(!queue.step(executor, undo), "the last batch reports no more work");
    expect(queue.progress().phase == EditPhase::Completed, "the operation completes");
    expect(queue.progress().appliedCells == queue.progress().plannedCells,
        "every planned cell was applied");
    expect(queue.progress().fraction() == 1.0, "a completed operation reports full progress");
    expect(queue.journalDepth() == 2, "each batch is one journal entry");
    expect(!queue.progress().historyTruncated, "a short operation keeps its whole history");

    // Undo pops the newest entry only.
    expect(queue.undoLast(undo), "undo succeeds");
    expect(queue.journalDepth() == 1, "undo removed exactly one entry");
    expect(queue.undoLast(undo) && !queue.canUndo(), "undo drains the journal");
    expect(!queue.undoLast(undo), "undo on an empty journal is refused");

    // ---- cancellation -------------------------------------------------------
    queue.reset();
    expect(queue.begin(queueLimits, plan, "cancel me") == EditRefusal::None, "a cancellable plan starts");
    queue.cancel();
    expect(!queue.step(executor, undo), "a cancelled queue stops before the next batch");
    expect(queue.progress().phase == EditPhase::Cancelled, "the operation is marked cancelled");
    expect(queue.progress().appliedCells == 0, "cancellation before the first batch applied nothing");

    // Cancellation between batches keeps what was already applied.
    queue.reset();
    expect(queue.begin(queueLimits, plan, "cancel midway") == EditRefusal::None, "a midway-cancel plan starts");
    expect(queue.step(executor, undo), "the first batch applies");
    queue.cancel();
    expect(!queue.step(executor, undo), "the second batch is not applied after cancellation");
    expect(queue.progress().phase == EditPhase::Cancelled, "the operation is cancelled");
    expect(queue.progress().appliedCells == 16ull * 16 * 16, "the applied batch is retained");
    expect(queue.canUndo(), "a cancelled operation can still be undone");

    // ---- failure ------------------------------------------------------------
    queue.reset();
    expect(queue.begin(queueLimits, plan, "fail me") == EditRefusal::None, "a failing plan starts");
    auto failing = [](RegionBox const&) -> std::vector<CellChange> {
        throw std::runtime_error("simulated world write failure");
    };
    expect(!queue.step(failing, undo), "a failing batch stops the operation");
    expect(queue.progress().phase == EditPhase::Failed, "the operation is marked failed");
    expect(queue.progress().message.find("simulated") != std::string::npos,
        "the failure message is retained");
    expect(queue.progress().appliedCells == 0, "a failed batch applied nothing");

    // ---- bounded journal ----------------------------------------------------
    queue.reset();
    // A plan with more batches than the journal bound.
    auto wide = request;
    wide.box = {{0, 0, 0}, {16 * 80, 1, 1}};
    auto wideLimits = limits;
    wideLimits.maxCells = 100000;
    wideLimits.maxExtent = 2000;
    expect(queue.begin(wideLimits, wide, "many batches") == EditRefusal::None, "a many-batch plan starts");
    expect(queue.progress().batches == 80, "the plan has one batch per chunk column");
    auto oneCell = [](RegionBox const& batch) {
        std::vector<CellChange> changes;
        CellChange change;
        change.pos = batch.min;
        change.after = {"minecraft:stone", {}};
        change.before = {"minecraft:air", {}};
        changes.push_back(std::move(change));
        return changes;
    };
    while (queue.step(oneCell, undo)) {}
    expect(queue.progress().phase == EditPhase::Completed, "the many-batch operation completes");
    expect(queue.journalDepth() == kMaxJournalEntries, "the journal is capped");
    expect(queue.progress().historyTruncated, "a truncated history is reported, not hidden");

    // ---- reset --------------------------------------------------------------
    queue.reset();
    expect(queue.progress().phase == EditPhase::Idle, "reset returns the queue to idle");
    expect(!queue.canUndo() && queue.batches().empty(), "reset drops the plan and the history");

    // ---- patterns -----------------------------------------------------------
    {
        BlockPattern pattern;
        std::string error;
        expect(!validatePattern(pattern, error), "an empty pattern is refused");
        expect(!error.empty(), "an empty pattern reports a reason");

        pattern.entries.push_back({{"minecraft:stone", {}}, 3});
        pattern.entries.push_back({{"minecraft:cobblestone", {}}, 1});
        expect(validatePattern(pattern, error), "a weighted pattern is admitted");
        expect(pattern.totalWeight() == 4, "the total weight is the sum of the entries");
        // Deterministic selection: the same ordinal always yields the same entry.
        auto const first = pattern.pick(0);
        auto const again = pattern.pick(0);
        expect(first && again && *first == *again, "pattern selection is deterministic");
        expect(first && first->name == "minecraft:stone", "the first ordinal picks the first entry");
        expect(pattern.pick(2) && pattern.pick(2)->name == "minecraft:stone",
            "the third ordinal is still inside the first entry's weight");
        expect(pattern.pick(3) && pattern.pick(3)->name == "minecraft:cobblestone",
            "the fourth ordinal reaches the second entry");
        // The ordinal wraps, so a large cell index is safe.
        expect(pattern.pick(4) && pattern.pick(4)->name == "minecraft:stone", "the ordinal wraps");
        expect(pattern.pick(1000000).has_value(), "a large ordinal still selects");

        // Zero weight is refused rather than silently skipped.
        BlockPattern zero;
        zero.entries.push_back({{"minecraft:stone", {}}, 0});
        expect(!validatePattern(zero, error), "a zero-weight pattern is refused");
        expect(!zero.pick(0), "a zero-weight pattern selects nothing");
        // A nameless entry is refused.
        BlockPattern nameless;
        nameless.entries.push_back({{"", {}}, 1});
        expect(!validatePattern(nameless, error), "a nameless pattern entry is refused");
        // Too many entries.
        BlockPattern many;
        for (std::size_t i = 0; i <= kMaxPatternEntries; ++i)
            many.entries.push_back({{"minecraft:stone", {}}, 1});
        expect(!validatePattern(many, error), "an oversized pattern is refused");
        // An excessive weight.
        BlockPattern heavy;
        heavy.entries.push_back({{"minecraft:stone", {}}, kMaxPatternWeight + 1});
        expect(!validatePattern(heavy, error), "an excessive weight is refused");
    }

    // ---- masks --------------------------------------------------------------
    {
        BlockStateRef const stone{"minecraft:stone", {}};
        BlockStateRef const air{"minecraft:air", {}};
        BlockStateRef const caveAir{"minecraft:cave_air", {}};
        BlockStateRef const stairsNorth{"minecraft:oak_stairs", "north"};
        BlockStateRef const stairsSouth{"minecraft:oak_stairs", "south"};

        BlockMask any;
        expect(any.empty() && any.matches(stone) && any.matches(air), "an Any mask matches everything");

        BlockMask airOnly;
        airOnly.kind = MaskKind::AirOnly;
        expect(airOnly.matches(air) && airOnly.matches(caveAir), "an AirOnly mask matches every air variant");
        expect(!airOnly.matches(stone), "an AirOnly mask rejects a solid block");

        BlockMask nonAir;
        nonAir.kind = MaskKind::NonAirOnly;
        expect(nonAir.matches(stone) && !nonAir.matches(air), "a NonAirOnly mask rejects air");

        BlockMask exact;
        exact.kind = MaskKind::ExactStates;
        exact.states.push_back(stairsNorth);
        expect(exact.matches(stairsNorth), "an exact mask matches the same state");
        expect(!exact.matches(stairsSouth), "an exact mask rejects a different state of the same block");
        expect(!exact.matches(stone), "an exact mask rejects a different block");
        // A name-only match would be a silent wrong-block bug, so the state
        // payload must participate in the comparison.
        BlockStateRef const stoneBricks{"minecraft:stone_bricks", {}};
        BlockMask stoneOnly;
        stoneOnly.kind = MaskKind::ExactStates;
        stoneOnly.states.push_back(stone);
        expect(!stoneOnly.matches(stoneBricks), "an exact mask does not prefix-match a longer block name");

        std::string error;
        BlockMask emptyExact;
        emptyExact.kind = MaskKind::ExactStates;
        expect(!validateMask(emptyExact, error), "an exact mask with no states is refused");
        expect(validateMask(any, error), "an Any mask is admitted");
        BlockMask nameless;
        nameless.kind = MaskKind::ExactStates;
        nameless.states.push_back({{}, {}});
        expect(!validateMask(nameless, error), "a nameless mask state is refused");
    }

    // ---- rotation and mirroring --------------------------------------------
    {
        BlockPos3 const size{3, 2, 5};
        // Zero turns is the identity.
        expect(rotateLocal({1, 1, 2}, 0, size) == (BlockPos3{1, 1, 2}), "zero turns is the identity");
        // One clockwise turn maps (x,z) -> (z, sizeX-1-x).
        expect(rotateLocal({0, 0, 0}, 1, size) == (BlockPos3{0, 0, 2}), "one turn moves the origin corner");
        expect(rotateLocal({2, 0, 0}, 1, size) == (BlockPos3{0, 0, 0}), "one turn moves the +X corner to the origin");
        // Four turns is the identity again.
        expect(rotateLocal({1, 1, 2}, 4, size) == (BlockPos3{1, 1, 2}), "four turns is the identity");
        // Negative turns normalise.
        expect(rotateLocal({1, 1, 2}, -4, size) == (BlockPos3{1, 1, 2}), "negative turns normalise");
        // The rotated size swaps X and Z on odd turns.
        expect(rotatedSize(size, 0) == size, "an even turn keeps the size");
        expect(rotatedSize(size, 1) == (BlockPos3{5, 2, 3}), "an odd turn swaps X and Z");
        expect(rotatedSize(size, 2) == size, "two turns keep the size");
        // Mirroring flips one axis.
        expect(mirrorLocal({0, 0, 0}, 1, size) == (BlockPos3{2, 0, 0}), "mirror X flips the X axis");
        expect(mirrorLocal({0, 0, 0}, 2, size) == (BlockPos3{0, 0, 4}), "mirror Z flips the Z axis");
        expect(mirrorLocal({1, 1, 2}, 0, size) == (BlockPos3{1, 1, 2}), "no mirror is the identity");
    }

    // ---- paste planning -----------------------------------------------------
    {
        std::vector<BlockPos3> const cells{{0, 0, 0}, {1, 0, 0}, {0, 0, 1}};
        BlockPos3 const size{2, 1, 2};
        auto const plan = planPaste(cells, size, 0, 0, {100, 64, -50});
        expect(plan.valid, "a simple paste plans");
        expect(plan.destination == (RegionBox{{100, 64, -50}, {102, 65, -48}}),
            "the destination box is the source extent at the origin");
        expect(plan.destinationCells.size() == cells.size(), "every source cell has a destination");
        expect(plan.destinationCells[0] == (BlockPos3{100, 64, -50}), "the origin cell maps to the origin");
        expect(plan.destinationCells[1] == (BlockPos3{101, 64, -50}), "the +X cell maps to +X");
        expect(plan.destinationCells[2] == (BlockPos3{100, 64, -49}), "the +Z cell maps to +Z");

        // A rotated paste swaps the destination extent.
        auto const rotated = planPaste(cells, size, 1, 0, {0, 0, 0});
        expect(rotated.valid, "a rotated paste plans");
        expect(rotated.destination == (RegionBox{{0, 0, 0}, {2, 1, 2}}),
            "a one-turn paste of a 2x1x2 source still occupies 2x1x2");
        // Every destination cell stays inside the destination box.
        for (auto const& cell : rotated.destinationCells)
            expect(rotated.destination.contains(cell), "a rotated destination cell stays inside the box");

        // Refusals.
        expect(!planPaste({}, size, 0, 0, {}).valid, "an empty source is refused");
        expect(!planPaste(cells, {0, 1, 1}, 0, 0, {}).valid, "a zero source size is refused");
        expect(!planPaste({{5, 0, 0}}, size, 0, 0, {}).valid, "a source cell outside the size is refused");
        expect(!planPaste({{-1, 0, 0}}, size, 0, 0, {}).valid, "a negative source cell is refused");
    }

    // ---- grid paste ---------------------------------------------------------
    {
        std::vector<BlockPos3> const cells{{0, 0, 0}};
        BlockPos3 const size{2, 1, 2};
        auto const grid = planGridPaste(cells, size, 0, 0, {0, 0, 0}, {2, 1, 2}, {2, 1, 2});
        expect(grid.size() == 4, "a 2x1x2 grid plans four copies");
        expect(grid[0].destination.min == (BlockPos3{0, 0, 0}), "the first copy is at the origin");
        expect(grid[1].destination.min == (BlockPos3{0, 0, 2}), "the second copy is one Z spacing away");
        expect(grid[2].destination.min == (BlockPos3{2, 0, 0}), "the third copy is one X spacing away");
        // Copies never overlap when the spacing equals the extent.
        for (std::size_t i = 0; i < grid.size(); ++i)
            for (std::size_t j = i + 1; j < grid.size(); ++j)
                expect(!grid[i].destination.overlaps(grid[j].destination), "grid copies never overlap");
        // A spacing smaller than the extent would overlap, so it is refused.
        expect(planGridPaste(cells, size, 0, 0, {0, 0, 0}, {1, 1, 1}, {2, 1, 1}).empty(),
            "a spacing smaller than the extent is refused");
        // Zero counts plan nothing.
        expect(planGridPaste(cells, size, 0, 0, {0, 0, 0}, {2, 1, 2}, {0, 1, 1}).empty(),
            "a zero count plans nothing");
        // An excessive total is refused rather than planned.
        expect(planGridPaste(cells, size, 0, 0, {0, 0, 0}, {2, 1, 2}, {100, 100, 1}).empty(),
            "an excessive grid total is refused");
    }

    // ---- move safety --------------------------------------------------------
    {
        RegionBox const source{{0, 0, 0}, {4, 4, 4}};
        expect(moveIsSafe(source, {{10, 0, 0}, {14, 4, 4}}), "a disjoint destination is safe");
        expect(!moveIsSafe(source, {{2, 0, 0}, {6, 4, 4}}), "an overlapping destination is unsafe");
        expect(moveIsSafe(source, {{4, 0, 0}, {8, 4, 4}}), "a touching destination is safe");
    }

    // ---- paste cells carry their own block identity -------------------------
    // A paste must copy the captured cells, not fill the destination with one
    // uniform block. The identity is a value, so this is testable without
    // Minecraft.
    {
        std::vector<PasteCell> const cells{
            {{0, 0, 0}, {"minecraft:stone", {}}},
            {{1, 0, 1}, {"minecraft:oak_stairs", "weirdo_direction"}}};
        BlockPos3 const size{2, 1, 2};
        auto const plan = planPasteCells(cells, size, 0, 0, {-8, 70, 3});
        expect(plan.valid, "a paste of identified cells plans");
        expect(plan.destinationCells.size() == 2, "both identified cells have a destination");
        expect(plan.destinationCells[0] == (BlockPos3{-8, 70, 3}),
            "the identified paste keeps the source offset");
        expect(plan.destinationCells[1] == (BlockPos3{-7, 70, 4}),
            "the second identified cell keeps its offset");
        // A cell without a block identity is refused rather than written as air.
        std::vector<PasteCell> nameless{{{0, 0, 0}, {"", {}}}};
        expect(!planPasteCells(nameless, size, 0, 0, {}).valid,
            "a paste cell without a block identity is refused");
        // An out-of-range cell is refused before any destination is produced.
        std::vector<PasteCell> outside{{{9, 0, 0}, {"minecraft:stone", {}}}};
        auto const refused = planPasteCells(outside, size, 0, 0, {});
        expect(!refused.valid && refused.destinationCells.empty(),
            "an out-of-range identified cell produces no partial plan");
    }

    // ---- identified grid paste ---------------------------------------------
    {
        std::vector<PasteCell> const identified{
            {{0, 0, 0}, {"minecraft:stone", {}}},
            {{1, 0, 1}, {"minecraft:glass", {}}}};
        BlockPos3 const size{2, 1, 2};
        auto const grid = planGridPasteCells(
            identified, size, 0, 0, {0, 0, 0}, {2, 1, 2}, {2, 1, 1});
        expect(grid.size() == 2, "an identified grid plans its copies");
        expect(grid[0].destinationCells.size() == 2, "each identified copy keeps both cells");
        expect(planGridPasteCells(identified, size, 0, 0, {0, 0, 0}, {1, 1, 1}, {2, 1, 1}).empty(),
            "an identified grid refuses an overlapping spacing");
        expect(planGridPasteCells(identified, size, 0, 0, {0, 0, 0}, {2, 1, 2}, {0, 1, 1}).empty(),
            "an identified grid refuses a zero count");
        expect(planGridPasteCells(identified, size, 0, 0, {0, 0, 0}, {2, 1, 2}, {100, 100, 1}).empty(),
            "an identified grid refuses an excessive total");
    }

    // ---- a rotated grid uses the ROTATED extent for the spacing check --------
    {
        std::vector<BlockPos3> const cells{{0, 0, 0}};
        // A 2x1x3 source rotated one turn occupies 3x1x2.
        expect(planGridPaste(cells, {2, 1, 3}, 1, 0, {0, 0, 0}, {2, 1, 3}, {2, 1, 1}).empty(),
            "a rotated grid refuses a spacing below the rotated extent");
        expect(planGridPaste(cells, {2, 1, 3}, 1, 0, {0, 0, 0}, {3, 1, 2}, {2, 1, 1}).size() == 2,
            "a rotated grid accepts a spacing equal to the rotated extent");
    }

    // ---- journal append (move source clear) ---------------------------------
    // A move clears its source only after the copy completed. The extra step is
    // journaled like a batch so it can be undone, and it is refused while the
    // operation is still running.
    {
        EditQueue journalQueue;
        EditLimits journalLimits;
        journalLimits.enabled = true;
        journalLimits.requireOperator = true;
        journalLimits.maxCells = 100000;
        journalLimits.maxExtent = 2000;
        auto journalPlan = request;
        journalPlan.box = {{0, 0, 0}, {16, 16, 16}};
        expect(journalQueue.begin(journalLimits, journalPlan, "move") == EditRefusal::None,
            "a move plan starts");
        expect(!journalQueue.appendJournal("clear", [] { return std::vector<CellChange>{}; }),
            "an appended step is refused while the operation is running");
        auto oneChange = [](RegionBox const& batch) {
            CellChange change;
            change.pos = batch.min;
            change.after = {"minecraft:stone", {}};
            change.before = {"minecraft:air", {}};
            return std::vector<CellChange>{change};
        };
        auto undo = [](EditJournalEntry const&) { return true; };
        while (journalQueue.step(oneChange, undo)) {}
        expect(journalQueue.progress().phase == EditPhase::Completed, "the move copy completes");
        auto const beforeAppend = journalQueue.progress().appliedCells;
        expect(journalQueue.appendJournal("move: clear source", [] {
                CellChange change;
                change.pos = {0, 0, 0};
                change.after = {"minecraft:air", {}};
                change.before = {"minecraft:stone", {}};
                return std::vector<CellChange>{change};
            }), "the source clear is appended after the copy completed");
        expect(journalQueue.progress().appliedCells == beforeAppend + 1,
            "the appended step is counted in the progress");
        expect(journalQueue.canUndo(), "the appended step is undoable");
        // An appended step that throws fails the operation instead of leaving a
        // half-applied move.
        EditQueue failingQueue;
        expect(failingQueue.begin(journalLimits, journalPlan, "move") == EditRefusal::None,
            "a second move plan starts");
        while (failingQueue.step(oneChange, undo)) {}
        expect(!failingQueue.appendJournal("clear", []() -> std::vector<CellChange> {
                throw std::runtime_error("world is not available");
            }), "a failing appended step is reported");
        expect(failingQueue.progress().phase == EditPhase::Failed,
            "a failing appended step fails the operation");
    }
}

} // namespace lholo::tests
