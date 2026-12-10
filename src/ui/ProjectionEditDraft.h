// LHolo - projection-edit draft (UI layer, engine-free)
//
// The menu model is rebuilt from scratch every rendered frame, so any value the
// user is typing into the projection-edit section must live outside it. This
// struct is that owner: the XYZ cell, the block id and the replace-from id are
// kept here across frames and only reset when the edited blueprint actually
// changes.
//
// Identity rules (asserted by tests):
//   * a different source path or world epoch is an intentional source/world
//     change and resets the draft to its defaults;
//   * a new structure generation also resets it, EXCEPT when the generation was
//     produced by this draft's own Apply (adoptGeneration), because the user is
//     still editing the same blueprint and must not lose the typed block id;
//   * clearing (no loaded structure) resets everything.
//
// This header is a leaf: no ImGui, no Minecraft, no LeviLamina.

#pragma once

#include <cstdint>
#include <string>

namespace lholo::ui {

inline constexpr char const* kDefaultProjectionEditBlock = "minecraft:stone";

struct ProjectionEditDraft {
    int         x{};
    int         y{};
    int         z{};
    std::string blockName{kDefaultProjectionEditBlock};
    std::string replaceFrom;

    // Identity of the blueprint this draft belongs to. `generation` is the
    // published structure generation, not a UI revision.
    std::uint64_t generation{};
    std::string   sourcePath;
    std::uint64_t worldEpoch{};
    bool          bound{};

    void resetValues() {
        x = y = z = 0;
        blockName = kDefaultProjectionEditBlock;
        replaceFrom.clear();
    }

    void clear() {
        *this = ProjectionEditDraft{};
    }

    // Binds to a published structure. Returns true when the identity changed
    // and the typed values were therefore reset.
    bool synchronize(std::uint64_t nextGeneration, std::string const& nextPath,
                     std::uint64_t nextWorldEpoch) {
        bool const changed = !bound || generation != nextGeneration
            || sourcePath != nextPath || worldEpoch != nextWorldEpoch;
        generation = nextGeneration;
        sourcePath = nextPath;
        worldEpoch = nextWorldEpoch;
        bound = nextGeneration != 0;
        if (changed) resetValues();
        return changed;
    }

    // Called after this draft's own Apply published a new generation. The
    // blueprint is the same one, so the typed values stay.
    void adoptGeneration(std::uint64_t nextGeneration) {
        if (!bound || nextGeneration == 0) return;
        generation = nextGeneration;
    }
};

} // namespace lholo::ui
