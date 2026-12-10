// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "projection/ProjectionController.h"
#include "resourcepacks/WorldPackReloadState.h"

#include "projection/hooks/ProjectionGameHooks.h"
#include "projection/hooks/ProjectionRenderHooks.h"
#include "projection/runtime/ProjectionSession.h"
#include "projection/runtime/ProjectionLifecycle.h"
#include "projection/runtime/ProjectionLiveAnchor.h"

#include "overlay/BoundsWireframe.h"

namespace lholo::projection::detail {

ProjectionController& projectionController() {
    static ProjectionController instance;
    return instance;
}

bool ProjectionController::installHooks() {
    if (!installProjectionGameHooks()) return false;
    if (!installProjectionRenderHooks()) {
        uninstallProjectionGameHooks();
        return false;
    }
    return true;
}

bool ProjectionController::uninstallHooks() {
    bool ok = true;
    ok = uninstallProjectionRenderHooks() && ok;
    ok = uninstallProjectionGameHooks() && ok;
    // Do not mutate projection-owned state here. App teardown removes hooks and
    // drains every typed detour first, then releases world/session state.
    return ok;
}

void ProjectionController::disableProjection() {
    auto lease=resourcepacks::state().enter(resourcepacks::Role::Projection);
    if(!lease)return;
    auto& session = ProjectionSession::getInstance();
    session.withLockedState(
        [](ProjectionState& state, overlay::BoundsWireframe& captureBounds) {
            resetProjectionState(state);
            captureBounds.clear();
        }
    );
    // A requested restore anchor belongs only to the projection being
    // activated. Explicit disable/close must not leak it into a later load.
    session.cancelAnchorRequest();
    session.cancelDimensionSuspension();
    // No projection is active any more, so a projection edit must not reuse an
    // anchor from the projection that was just released.
    liveAnchorPublication().clear();
}

} // namespace lholo::projection::detail
