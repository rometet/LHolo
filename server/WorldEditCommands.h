// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Permission-gated world-edit commands (LH-06).
//
// The command surface is deliberately narrow: it exposes exactly the operations
// the policy admits, and every one of them re-checks the policy at execution
// time. A command handler that "already checked" is not trusted, because the
// config can be reloaded between the check and the write.
//
// Permission model, in order:
//   1. the command itself requires GameDirectors (operator) to register;
//   2. `world_edit.enabled` must be true;
//   3. the caller's role must be Member or Admin;
//   4. `world_edit.require_operator` gates non-operators when set;
//   5. the box must be inside the configured fence and within the budgets.
//
// Every refusal is reported with its own message so an administrator can tell
// "the feature is off" from "that selection is too large".

#pragma once

namespace lholo::sync {

bool registerWorldEditCommands();

} // namespace lholo::sync
