// LHolo - projection edit overlay regression checks (LH-03 / LH-04 / LH-05).
//
// Pure model: no Minecraft, no renderer, no file IO. The overlay is exercised
// with integer identities standing in for `Block const*` so the tests can prove
// the "not edited" vs "erased (air)" distinction without a game process.
#pragma once

#include "structure/ProjectionEditModel.h"
#include "structure/ProjectionEditApply.h"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace lholo::tests {
template <typename Check>
void runProjectionEditChecks(Check check) {
    using namespace structure;
    // The shared runner takes a single bool; keep the diagnostic text by
    // reporting it here before delegating, so a failure names the rule.
    auto expect = [&](bool ok, char const* message) {
        if (!ok) std::fprintf(stderr, "ProjectionEditChecks: %s\n", message);
        check(ok);
    };
    auto const stone = reinterpret_cast<EditBlockRef>(static_cast<std::uintptr_t>(1));
    auto const dirt = reinterpret_cast<EditBlockRef>(static_cast<std::uintptr_t>(2));
    auto const glass = reinterpret_cast<EditBlockRef>(static_cast<std::uintptr_t>(3));

    ProjectionEditModel model;
    expect(!model.bound(), "a fresh model is unbound");
    expect(!model.setCell({0, 0, 0}, stone), "an unbound model refuses edits");
    expect(!model.fillBox({0, 0, 0}, {1, 1, 1}, stone), "an unbound model refuses fills");

    model.bind(7, {4, 3, 5});
    expect(model.bound() && model.generation() == 7, "bind records the structure generation");
    expect(model.size() == Cell{4, 3, 5}, "bind records the local size");
    expect(model.editCount() == 0 && !model.dirty(), "bind starts with no edits");
    expect(!model.canUndo() && !model.canRedo(), "bind starts with empty history");

    // Bounds are half-open on the maximum side and reject negative cells.
    expect(model.contains({0, 0, 0}) && model.contains({3, 2, 4}), "inclusive corners are inside");
    expect(!model.contains({4, 0, 0}) && !model.contains({0, 3, 0}) && !model.contains({0, 0, 5}),
        "the maximum corner is exclusive");
    expect(!model.contains({-1, 0, 0}), "negative cells are outside");
    expect(!model.setCell({4, 0, 0}, stone), "out-of-bounds edit refused");
    expect(!model.setCell({-1, 0, 0}, stone), "negative edit refused");

    // "Not edited" and "erased" must stay distinguishable.
    expect(!model.edited({1, 1, 1}), "an untouched cell has no overlay value");
    expect(model.setCell({1, 1, 1}, stone, "place stone"), "single-cell edit accepted");
    expect(model.edited({1, 1, 1}) && *model.edited({1, 1, 1}) == stone, "overlay returns the edited value");
    expect(model.editCount() == 1 && model.dirty(), "edit count and dirty flag track the overlay");
    expect(!model.setCell({1, 1, 1}, stone), "an identical value is not a new edit");
    expect(model.setCell({1, 1, 1}, nullptr, "erase"), "erasing an edited cell is an edit");
    expect(model.edited({1, 1, 1}) && *model.edited({1, 1, 1}) == nullptr,
        "an erased cell is engaged-and-null, not absent");
    // Without a base lookup the model cannot prove a cell is already air, so it
    // records the erase rather than guessing.
    expect(model.setCell({2, 2, 2}, nullptr), "erasing an unknown cell is recorded");
    expect(model.edited({2, 2, 2}) && *model.edited({2, 2, 2}) == nullptr, "the recorded erase is engaged-null");
    // With a base lookup, erasing a cell the base already reports as air is a
    // no-op, while erasing a real base block is a genuine edit.
    auto const airBase = [](Cell) -> std::optional<EditBlockRef> { return EditBlockRef{}; };
    auto const stoneBase = [stone](Cell) -> std::optional<EditBlockRef> { return stone; };
    expect(!model.setCell({3, 2, 4}, nullptr, "already air", airBase), "erasing base air is a no-op");
    expect(!model.edited({3, 2, 4}), "the base-air no-op left no overlay entry");
    expect(model.setCell({3, 2, 4}, nullptr, "erase base block", stoneBase), "erasing a base block is an edit");
    expect(model.edited({3, 2, 4}) && *model.edited({3, 2, 4}) == nullptr, "the base block is now erased");
    // Writing the base value back removes the overlay entry rather than storing
    // a redundant one, so the model stays a description of real differences.
    expect(model.setCell({3, 2, 4}, stone, "restore base", stoneBase), "writing the base value is an edit");
    expect(!model.edited({3, 2, 4}), "restoring the base value clears the overlay entry");
    expect(model.undo() && model.edited({3, 2, 4}) && *model.edited({3, 2, 4}) == nullptr,
        "undo restores the erase after a base-value restore");

    // Effective value falls back to the base structure only when not edited.
    auto const baseLookup = [](Cell) { return reinterpret_cast<EditBlockRef>(static_cast<std::uintptr_t>(99)); };
    expect(model.effective({0, 0, 0}, baseLookup) == baseLookup({0, 0, 0}), "un-edited cells read the base structure");
    expect(model.effective({1, 1, 1}, baseLookup) == nullptr, "erased cells do not fall back to the base");
    expect(model.effective({0, 0, 0}) == nullptr, "without a base lookup an un-edited cell is air");

    // Undo/redo is transaction based and restores the exact previous overlay.
    model.clearEdits();
    expect(model.setCell({0, 0, 0}, stone, "a"), "transaction a");
    expect(model.setCell({1, 0, 0}, dirt, "b"), "transaction b");
    expect(model.undoDepth() == 2 && model.nextUndoLabel() && *model.nextUndoLabel() == "b",
        "the newest transaction is undone first");
    expect(model.undo(), "undo b");
    expect(!model.edited({1, 0, 0}) && model.edited({0, 0, 0}), "undo b removed only b");
    expect(model.canRedo() && model.nextRedoLabel() && *model.nextRedoLabel() == "b", "redo b is available");
    expect(model.redo(), "redo b");
    expect(model.edited({1, 0, 0}) && *model.edited({1, 0, 0}) == dirt, "redo restored b");
    expect(!model.canRedo(), "redo stack is consumed");
    // A new edit after undo drops the redo branch.
    expect(model.undo(), "undo b again");
    expect(model.setCell({2, 0, 0}, glass, "c"), "new edit after undo");
    expect(!model.canRedo(), "a new edit invalidates the redo branch");
    expect(model.undoDepth() == 2, "history keeps a and c");

    // A bulk fill is ONE transaction: one undo reverses the whole box.
    model.clearEdits();
    expect(model.fillBox({0, 0, 0}, {2, 2, 2}, stone, "fill 2x2x2"), "box fill accepted");
    expect(model.editCount() == 8, "box fill covers the whole volume");
    expect(model.undoDepth() == 1, "a box fill is a single transaction");
    expect(model.undo(), "undo the fill");
    expect(model.editCount() == 0, "one undo reverses the whole fill");
    expect(model.redo() && model.editCount() == 8, "redo restores the whole fill");

    // Refused fills leave no partial edit behind.
    model.clearEdits();
    expect(!model.fillBox({0, 0, 0}, {0, 2, 2}, stone), "an empty box is refused");
    expect(!model.fillBox({3, 0, 0}, {5, 1, 1}, stone), "a box past the maximum is refused");
    expect(!model.fillBox({-1, 0, 0}, {1, 1, 1}, stone), "a negative box is refused");
    expect(model.editCount() == 0, "refused fills changed nothing");
    // The per-operation volume bound is enforced before any mutation.
    expect(model.fillBox({0, 0, 0}, {4, 3, 5}, stone), "a box exactly at the volume limit is accepted");
    expect(model.editCount() == 60, "the full volume was filled");
    model.clearEdits();

    // replaceWhere is predicate driven and also one transaction.
    model.clearEdits();
    expect(model.setCell({0, 0, 0}, stone), "seed stone");
    expect(model.setCell({1, 0, 0}, dirt), "seed dirt");
    auto const onlyStone = [stone](Cell, EditBlockRef value) { return value == stone; };
    expect(model.replaceWhere(onlyStone, glass, "stone -> glass"), "replace matching cells");
    expect(model.edited({0, 0, 0}) && *model.edited({0, 0, 0}) == glass, "matching cell replaced");
    expect(model.edited({1, 0, 0}) && *model.edited({1, 0, 0}) == dirt, "non-matching cell untouched");
    expect(model.undoDepth() == 3, "replace is one transaction");
    expect(model.undo() && model.edited({0, 0, 0}) && *model.edited({0, 0, 0}) == stone,
        "one undo reverses the whole replace");
    expect(!model.replaceWhere(nullptr, glass), "a missing predicate is refused");
    expect(!model.replaceWhere([](Cell, EditBlockRef) { return false; }, glass),
        "a replace that matches nothing is refused");

    // Connected selection is face-connected only and bounded.
    model.clearEdits();
    expect(model.fillBox({0, 0, 0}, {3, 1, 1}, stone, "row"), "seed a row");
    auto const isStone = [stone](Cell, EditBlockRef value) { return value == stone; };
    auto const region = model.connectedRegion({0, 0, 0}, isStone);
    expect(region && region->size() == 3, "the connected row is selected");
    expect(!model.connectedRegion({0, 1, 0}, isStone), "a non-matching start cell selects nothing");
    expect(!model.connectedRegion({9, 9, 9}, isStone), "an out-of-bounds start selects nothing");
    // Diagonal neighbours are not connected.
    model.clearEdits();
    expect(model.setCell({0, 0, 0}, stone), "diagonal seed a");
    expect(model.setCell({1, 1, 0}, stone), "diagonal seed b");
    auto const diagonal = model.connectedRegion({0, 0, 0}, isStone);
    expect(diagonal && diagonal->size() == 1, "diagonal cells are not face-connected");
    // Applying a selection is one transaction.
    model.clearEdits();
    expect(model.fillBox({0, 0, 0}, {2, 1, 1}, stone, "seed"), "seed two cells");
    auto const selected = model.connectedRegion({0, 0, 0}, isStone);
    expect(selected && selected->size() == 2, "selection covers both cells");
    expect(model.applySelection(*selected, glass, "selection -> glass"), "apply the selection");
    expect(model.edited({0, 0, 0}) && *model.edited({0, 0, 0}) == glass
        && model.edited({1, 0, 0}) && *model.edited({1, 0, 0}) == glass, "selection applied to every cell");
    expect(model.undoDepth() == 2, "applySelection is one transaction");
    expect(!model.applySelection({}, glass), "an empty selection is refused");
    expect(!model.applySelection({{9, 9, 9}}, glass), "an out-of-bounds selection is refused");

    // Rebinding to another generation discards edits and history: a stale
    // overlay must never leak into a different structure.
    model.clearEdits();
    expect(model.setCell({0, 0, 0}, stone), "edit before rebind");
    model.bind(8, {2, 2, 2});
    expect(model.generation() == 8 && model.editCount() == 0 && !model.canUndo() && !model.canRedo(),
        "rebind clears the overlay and both history stacks");
    expect(!model.contains({3, 0, 0}), "rebind adopts the new size");
    model.reset();
    expect(!model.bound() && model.generation() == 0 && model.editCount() == 0, "reset unbinds the model");

    // History is bounded: the oldest transaction is dropped, not the newest.
    model.bind(9, {1, 1, 1});
    for (int i = 0; i < static_cast<int>(kMaxEditTransactions) + 8; ++i) {
        // Alternate the value so every edit is a real change.
        expect(model.setCell({0, 0, 0}, i % 2 ? stone : dirt, "cycle"), "bounded history edit");
    }
    expect(model.undoDepth() == kMaxEditTransactions, "history is capped at the documented maximum");
    expect(model.nextUndoLabel() && *model.nextUndoLabel() == "cycle", "the newest transaction is retained");

    // ---- applyProjectionEdits: overlay -> new immutable structure ----------
    // The apply step stores real `Block const*` identities, so the fixture uses
    // distinct non-null addresses as opaque block identities.
    auto const blockA = reinterpret_cast<Block const*>(static_cast<std::uintptr_t>(0x1000));
    auto const blockB = reinterpret_cast<Block const*>(static_cast<std::uintptr_t>(0x2000));
    auto makeBase = [blockA] {
        auto base = std::make_shared<LoadedStructure>();
        base->sizeX = 3;
        base->sizeY = 1;
        base->sizeZ = 2;
        base->volume = 6;
        base->generation = 40;
        base->sourcePath = "fixture.mcstructure";
        base->regions.push_back({0, 0, 0, 3, 1, 2, "main"});
        base->sourceRegions = base->regions;
        // XYZ-sorted, as every loader publishes it.
        for (int x = 0; x < 3; ++x)
            for (int z = 0; z < 2; ++z)
                base->renderBlocks.push_back({x, 0, z, blockA, nullptr, {}, 0, -1, 0});
        base->primaryBlocks = base->renderBlocks.size();
        return base;
    };
    auto const base = makeBase();
    auto const baseCount = base->renderBlocks.size();
    auto const baseFirst = base->renderBlocks[0].block;

    ProjectionEditModel applyModel;
    applyModel.bind(base->generation, Cell{base->sizeX, base->sizeY, base->sizeZ});
    auto const resolveTo = [blockB](Cell local) -> std::optional<StructureBlock> {
        return StructureBlock{static_cast<int>(local.x), static_cast<int>(local.y),
            static_cast<int>(local.z), blockB, nullptr, {}, 0, -1, 0};
    };

    // An empty overlay returns the base unchanged: no copy, no generation bump.
    auto const unchanged = applyProjectionEdits(base, applyModel, resolveTo, 41);
    expect(unchanged.structure == base && unchanged.applied == 0 && unchanged.erased == 0,
        "an empty overlay returns the base unchanged");

    // A stale overlay (different generation) must never be applied.
    applyModel.bind(999, Cell{base->sizeX, base->sizeY, base->sizeZ});
    expect(applyModel.setCell({0, 0, 0}, blockB), "stale overlay edit");
    auto const stale = applyProjectionEdits(base, applyModel, resolveTo, 41);
    expect(stale.structure == base && stale.applied == 0, "a stale overlay is refused");

    applyModel.bind(base->generation, Cell{base->sizeX, base->sizeY, base->sizeZ});
    expect(applyModel.setCell({1, 0, 0}, blockB, "replace"), "replace one cell");
    auto const replaced = applyProjectionEdits(base, applyModel, resolveTo, 41);
    expect(replaced.structure && replaced.structure != base, "an applied edit produces a new structure");
    expect(replaced.applied == 1 && replaced.erased == 0, "one cell replaced");
    expect(replaced.structure->renderBlocks.size() == baseCount, "replacing keeps the cell count");
    expect(replaced.structure->generation == 41, "the edited view gets the caller's generation");
    expect(base->renderBlocks.size() == baseCount && base->renderBlocks[0].block == baseFirst,
        "the published base structure is not mutated");
    expect(base->generation == 40, "the base generation is unchanged");
    // The replaced cell is at the same sorted position with the new identity.
    auto const replacedIndex = replaced.structure->renderBlocks.find(1, 0, 0);
    expect(replacedIndex.has_value(), "the replaced cell is still present");
    expect(replaced.structure->renderBlocks[*replacedIndex].block == blockB, "the replaced cell holds the new block");
    expect(replaced.structure->renderBlocks[*replacedIndex].x == 1
        && replaced.structure->renderBlocks[*replacedIndex].z == 0, "the replaced cell keeps its coordinate");
    // XYZ ordering survives the merge.
    bool sorted = true;
    for (std::size_t i = 1; i < replaced.structure->renderBlocks.size(); ++i) {
        auto const& a = replaced.structure->renderBlocks[i - 1];
        auto const& b = replaced.structure->renderBlocks[i];
        if (std::tuple{a.x, a.y, a.z} >= std::tuple{b.x, b.y, b.z}) sorted = false;
    }
    expect(sorted, "the merged cell list stays XYZ sorted");

    // Erasing removes the cell entirely.
    applyModel.clearEdits();
    expect(applyModel.eraseCell({2, 0, 1}, "erase"), "erase one cell");
    auto const erased = applyProjectionEdits(base, applyModel, resolveTo, 42);
    expect(erased.erased == 1 && erased.applied == 0, "one cell erased");
    expect(erased.structure->renderBlocks.size() == baseCount - 1, "erasing removes exactly one cell");
    expect(!erased.structure->renderBlocks.find(2, 0, 1).has_value(), "the erased cell is gone");

    // A resolver that cannot represent the edit leaves the base cell and counts it.
    applyModel.clearEdits();
    expect(applyModel.setCell({0, 0, 0}, blockB), "unresolvable edit");
    auto const unresolved = applyProjectionEdits(
        base, applyModel, [](Cell) { return std::optional<StructureBlock>{}; }, 43);
    expect(unresolved.unresolved == 1 && unresolved.applied == 0, "an unresolvable edit is counted, not applied");
    expect(unresolved.structure->renderBlocks.size() == baseCount, "an unresolvable edit keeps the base cell");

    // A generation collision is refused rather than producing a duplicate key.
    applyModel.clearEdits();
    expect(applyModel.setCell({0, 0, 0}, blockB), "collision edit");
    auto const collision = applyProjectionEdits(base, applyModel, resolveTo, base->generation);
    expect(collision.structure == base && collision.applied == 0, "a generation collision is refused");
    auto const zeroGeneration = applyProjectionEdits(base, applyModel, resolveTo, 0);
    expect(zeroGeneration.structure == base, "generation zero is refused");

    // A null base is refused without dereferencing.
    auto const nullBase = applyProjectionEdits({}, applyModel, resolveTo, 44);
    expect(!nullBase.structure, "a null base produces no structure");
}
} // namespace lholo::tests
