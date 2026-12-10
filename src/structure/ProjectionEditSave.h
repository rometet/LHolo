// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Saving an edited projection back to a .mcstructure file (LH-05, save side).
//
// Boundary, matching the rest of the edit feature:
//   * the published `LoadedStructure` is the single source of truth, so the
//     saved file is exactly what the renderer, verifier, materials and Easy
//     Place are currently showing - not a second, divergent copy;
//   * pending (unapplied) overlay edits are refused rather than silently
//     dropped. Losing an edit because the user pressed Save before Apply would
//     be a data-loss bug, so the caller gets a distinct status instead;
//   * the file is written through io::writeOutputAtomically, so a failed or
//     interrupted save leaves the previous file intact;
//   * the native block -> palette conversion is the only part that touches the
//     engine; the byte layout itself lives in the engine-free
//     formats/McstructureWriter.h and is unit tested without Minecraft.
//
// Threading: runs on the game tick / Present control plane, like the existing
// capture export. No native pointer is retained after the call returns.

#pragma once

#include <filesystem>
#include <string>

namespace lholo::structure::edit {

enum class SaveResult {
    Saved,
    NoStructure,      // nothing is loaded
    PendingEdits,     // the overlay still has unapplied edits
    UnsupportedSource,// the loaded structure came from a format we cannot write
    WriteFailed,      // encoding or file replacement failed
};

// Writes the currently published structure to `output`. On failure `error`
// carries a language-neutral diagnostic fragment for the log; the UI status is
// chosen from the returned enum so it follows the selected language.
SaveResult saveLoadedStructure(std::filesystem::path const& output, std::string& error);

} // namespace lholo::structure::edit
