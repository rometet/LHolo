// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Minecraft interface hooks that do not depend on active ProjectionState:
// tessellation virtual-world queries and the client-side /lholo command.

#pragma once

namespace lholo::projection::detail {

bool installProjectionGameHooks();
bool uninstallProjectionGameHooks();
// True while the BlockSource read hooks that expose the projection's virtual
// blocks are installed. Native pick block only substitutes ghost blocks through
// these hooks, so the creative pick action must not run without them.
bool projectionBlockQueryHookActive();

} // namespace lholo::projection::detail
