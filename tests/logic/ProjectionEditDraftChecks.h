#pragma once
// Regression for the projection-edit draft and the anchor-reuse policy.
//
// The user-visible bugs these cover:
//   * XYZ / block id could not be changed because the values lived in a
//     per-frame MenuModel and were reset before the next keystroke;
//   * Apply teleported the projection to the player's feet because the new
//     generation was published without reusing the live placement anchor.

#include "structure/ProjectionEditAnchor.h"
#include "ui/ProjectionEditDraft.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

namespace lholo::tests {

template <class Check>
void runProjectionEditDraftChecks(Check check) {
    using lholo::ui::ProjectionEditDraft;
    using lholo::structure::edit::reusableEditAnchor;
    // The shared runner takes a single bool; report the rule name first so a
    // failure says which invariant broke.
    auto expect = [&](bool ok, char const* message) {
        if (!ok) std::fprintf(stderr, "ProjectionEditDraftChecks: %s\n", message);
        check(ok);
    };

    // ---- draft: values survive a per-frame model rebuild -------------------
    ProjectionEditDraft draft;
    expect(!draft.bound, "a fresh draft is unbound");
    expect(draft.blockName == lholo::ui::kDefaultProjectionEditBlock,
        "a fresh draft starts from the default block id");

    expect(draft.synchronize(11, "a.mcstructure", 7), "the first bind is a change");
    expect(draft.bound && draft.generation == 11, "the draft binds the generation");
    // Simulate the controller copy-back after a frame where the user typed.
    draft.x = 12; draft.y = -3; draft.z = 40;
    draft.blockName = "minecraft:glass";
    draft.replaceFrom = "minecraft:stone";
    // Next frame: same generation/path/world -> nothing is reset.
    expect(!draft.synchronize(11, "a.mcstructure", 7), "a plain frame rebuild is not a change");
    expect(draft.x == 12 && draft.y == -3 && draft.z == 40,
        "typed XYZ survives a per-frame model rebuild");
    expect(draft.blockName == "minecraft:glass",
        "typed block id survives a per-frame model rebuild");
    expect(draft.replaceFrom == "minecraft:stone",
        "typed replace-from id survives a per-frame model rebuild");

    // Multi-character typing is just successive copy-backs; nothing truncates.
    for (char const c : std::string{"_tiles"}) {
        draft.blockName.push_back(c);
        (void)draft.synchronize(11, "a.mcstructure", 7);
    }
    expect(draft.blockName == "minecraft:glass_tiles",
        "multi-character typing is preserved verbatim");

    // ---- draft: intentional source/world changes reset it ------------------
    expect(draft.synchronize(12, "a.mcstructure", 7), "a new generation is a change");
    expect(draft.x == 0 && draft.y == 0 && draft.z == 0, "a new generation resets XYZ");
    expect(draft.blockName == lholo::ui::kDefaultProjectionEditBlock,
        "a new generation resets the block id");
    expect(draft.replaceFrom.empty(), "a new generation resets the replace-from id");

    draft.x = 5; draft.blockName = "minecraft:stone_bricks";
    expect(draft.synchronize(12, "b.mcstructure", 7), "a different source path is a change");
    expect(draft.x == 0 && draft.blockName == lholo::ui::kDefaultProjectionEditBlock,
        "a different source path resets the draft");
    draft.x = 6;
    expect(draft.synchronize(12, "b.mcstructure", 8), "a different world epoch is a change");
    expect(draft.x == 0, "a different world resets the draft");

    // ---- draft: this draft's own Apply keeps the typed values --------------
    draft.x = 9; draft.blockName = "minecraft:deepslate_tiles";
    draft.adoptGeneration(13);
    expect(draft.generation == 13, "Apply adopts the published generation");
    expect(!draft.synchronize(13, "b.mcstructure", 8), "the adopted generation is not a change");
    expect(draft.x == 9 && draft.blockName == "minecraft:deepslate_tiles",
        "this draft's own Apply keeps the typed values");
    // A different generation published by someone else still resets.
    expect(draft.synchronize(14, "b.mcstructure", 8), "an unrelated generation is a change");
    expect(draft.x == 0, "an unrelated generation resets the draft");

    // An unbound draft cannot adopt a generation out of thin air.
    ProjectionEditDraft unbound;
    unbound.adoptGeneration(21);
    expect(!unbound.bound && unbound.generation == 0,
        "an unbound draft ignores adoptGeneration");

    // clear() drops everything, including the identity.
    draft.clear();
    expect(!draft.bound && draft.generation == 0 && draft.sourcePath.empty(),
        "clear drops the draft identity");
    expect(draft.blockName == lholo::ui::kDefaultProjectionEditBlock,
        "clear restores the default block id");

    // ---- anchor reuse: only the exact live generation is acceptable -------
    using Anchor = std::array<int, 3>;
    expect(!reusableEditAnchor(std::nullopt, 0, 11), "no live anchor is refused");
    expect(!reusableEditAnchor(Anchor{1, 2, 3}, 10, 11),
        "an anchor from another generation is refused");
    expect(!reusableEditAnchor(Anchor{1, 2, 3}, 11, 0), "a zero expected generation is refused");
    auto const reused = reusableEditAnchor(Anchor{-4, 70, 9}, 11, 11);
    expect(reused && *reused == (Anchor{-4, 70, 9}),
        "the live anchor of the edited generation is reused, including negative coordinates");
    // Repeated Apply: the second commit sees the generation the first one
    // published, so the same anchor is still reusable.
    expect(reusableEditAnchor(Anchor{-4, 70, 9}, 12, 12).has_value(),
        "a repeated Apply reuses the anchor of the new generation");
    expect(!reusableEditAnchor(Anchor{-4, 70, 9}, 11, 12),
        "a stale anchor is not reused after the generation moved");
}

} // namespace lholo::tests
