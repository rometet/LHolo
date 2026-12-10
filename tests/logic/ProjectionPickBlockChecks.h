// LHolo logic checks for the creative projection Pick Block policy.
// Pure decisions only; the native pick is NOT_RUN here.
#pragma once

#include "place/ProjectionPickBlockPolicy.h"

#include <functional>
#include <string_view>

namespace lholo::tests {

inline void runProjectionPickBlockChecks(std::function<void(bool)> const& check) {
    using lholo::place::ProjectionPickBlockAction;
    using lholo::place::ProjectionPickBlockContext;
    using lholo::place::decideProjectionPickBlock;

    ProjectionPickBlockContext valid{};
    valid.middleButtonEdge = true;
    valid.creative = true;
    valid.gameInputEnabled = true;
    valid.projectionAvailable = true;
    valid.runtimeAvailable = true;
    valid.targetIsVisibleGhost = true;
    valid.targetInReach = true;
    valid.itemMappingSupported = true;

    check(decideProjectionPickBlock(valid) == ProjectionPickBlockAction::NativePick);

    // One physical press -> one action. Without a fresh down edge the policy
    // must never fire again (no tick/poll repeat).
    auto noEdge = valid;
    noEdge.middleButtonEdge = false;
    check(decideProjectionPickBlock(noEdge) == ProjectionPickBlockAction::ForwardToVanilla);

    // Creative-only and in-game only.
    auto survival = valid;
    survival.creative = false;
    check(decideProjectionPickBlock(survival) == ProjectionPickBlockAction::ForwardToVanilla);
    auto adventure = valid;
    adventure.creative = false;
    check(decideProjectionPickBlock(adventure) == ProjectionPickBlockAction::ForwardToVanilla);
    auto menu = valid;
    menu.gameInputEnabled = false;
    check(decideProjectionPickBlock(menu) == ProjectionPickBlockAction::ForwardToVanilla);

    // No projection / unavailable runtime: vanilla middle click is preserved.
    auto noProjection = valid;
    noProjection.projectionAvailable = false;
    noProjection.targetIsVisibleGhost = false;
    check(decideProjectionPickBlock(noProjection) == ProjectionPickBlockAction::ForwardToVanilla);
    auto noRuntime = valid;
    noRuntime.runtimeAvailable = false;
    check(decideProjectionPickBlock(noRuntime) == ProjectionPickBlockAction::ForwardToVanilla);

    // Real block under the crosshair, an occluded ghost, or an entity in front:
    // keep vanilla behavior.
    auto realBlock = valid;
    realBlock.targetIsVisibleGhost = false;
    check(decideProjectionPickBlock(realBlock) == ProjectionPickBlockAction::ForwardToVanilla);
    auto unreachable = valid;
    unreachable.targetInReach = false;
    check(decideProjectionPickBlock(unreachable) == ProjectionPickBlockAction::ForwardToVanilla);
    auto entity = valid;
    entity.entityBeforeTarget = true;
    check(decideProjectionPickBlock(entity) == ProjectionPickBlockAction::ForwardToVanilla);
    auto unsupported = valid;
    unsupported.itemMappingSupported = false;
    check(decideProjectionPickBlock(unsupported) == ProjectionPickBlockAction::ForwardToVanilla);

    // GUI/capture/hotkey ownership always wins over the native pick.
    auto gui = valid;
    gui.guiVisible = true;
    check(decideProjectionPickBlock(gui) == ProjectionPickBlockAction::ForwardToVanilla);
    auto companion = valid;
    companion.companionVisible = true;
    check(decideProjectionPickBlock(companion) == ProjectionPickBlockAction::ForwardToVanilla);
    auto capture = valid;
    capture.hotkeyCaptureActive = true;
    check(decideProjectionPickBlock(capture) == ProjectionPickBlockAction::ForwardToVanilla);
    auto bound = valid;
    bound.middleBoundToHotkey = true;
    check(decideProjectionPickBlock(bound) == ProjectionPickBlockAction::ForwardToVanilla);

    // A middle-button assignment and a GUI both present still cannot be
    // reordered into a pick by any other valid flag.
    auto allBlocked = valid;
    allBlocked.guiVisible = true;
    allBlocked.hotkeyCaptureActive = true;
    allBlocked.middleBoundToHotkey = true;
    check(decideProjectionPickBlock(allBlocked) == ProjectionPickBlockAction::ForwardToVanilla);

    // Determinism: the same snapshot yields the same decision.
    check(decideProjectionPickBlock(valid) == decideProjectionPickBlock(valid));

    // --- Round 4: window-procedure request gate -----------------------------
    using lholo::place::ProjectionPickDeferralAction;
    using lholo::place::ProjectionPickDeferralContext;
    using lholo::place::ProjectionPickDeferralReason;
    using lholo::place::ProjectionPickRequestAction;
    using lholo::place::ProjectionPickRequestContext;
    using lholo::place::decideProjectionPickDeferral;
    using lholo::place::decideProjectionPickRequest;
    using lholo::place::projectionPickDeferralReasonName;

    ProjectionPickRequestContext request{};
    request.middleButtonEdge = true;
    request.foregroundGameWindow = true;
    request.projectionLoaded = true;
    request.projectionVisible = true;
    request.runtimeAvailable = true;
    check(decideProjectionPickRequest(request) == ProjectionPickRequestAction::QueueDeferred);

    auto forwardedRequest = request;
    forwardedRequest.middleButtonEdge = false;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);
    forwardedRequest = request;
    forwardedRequest.foregroundGameWindow = false;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);
    forwardedRequest = request;
    forwardedRequest.projectionLoaded = false;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);
    forwardedRequest = request;
    forwardedRequest.projectionVisible = false;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);
    forwardedRequest = request;
    forwardedRequest.runtimeAvailable = false;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);
    forwardedRequest = request;
    forwardedRequest.guiVisible = true;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);
    forwardedRequest = request;
    forwardedRequest.companionVisible = true;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);
    forwardedRequest = request;
    forwardedRequest.hotkeyCaptureActive = true;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);
    forwardedRequest = request;
    forwardedRequest.middleBoundToHotkey = true;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);
    forwardedRequest = request;
    forwardedRequest.requestPending = true;
    check(decideProjectionPickRequest(forwardedRequest) == ProjectionPickRequestAction::ForwardToVanilla);

    // --- Round 4: simulation-tick deferral gate -----------------------------
    ProjectionPickDeferralContext deferral{};
    deferral.pending = true;
    deferral.ageMs = 0;
    deferral.requestFromWindowProc = true;
    deferral.executingOnGameTickThread = true;
    deferral.sessionCurrent = true;
    deferral.windowCurrent = true;
    deferral.foregroundGameWindow = true;
    deferral.gameInputEnabled = true;
    auto deferralDecision = decideProjectionPickDeferral(deferral);
    check(deferralDecision.action == ProjectionPickDeferralAction::EvaluateTarget);
    check(deferralDecision.reason == ProjectionPickDeferralReason::None);

    auto noRequest = deferral;
    noRequest.pending = false;
    deferralDecision = decideProjectionPickDeferral(noRequest);
    check(deferralDecision.action == ProjectionPickDeferralAction::Drop
        && deferralDecision.reason == ProjectionPickDeferralReason::NoPendingRequest);

    auto stale = deferral;
    stale.ageMs = deferral.maxAgeMs + 1;
    deferralDecision = decideProjectionPickDeferral(stale);
    check(deferralDecision.action == ProjectionPickDeferralAction::Drop
        && deferralDecision.reason == ProjectionPickDeferralReason::StaleRequest);
    auto boundary = deferral;
    boundary.ageMs = boundary.maxAgeMs;
    check(decideProjectionPickDeferral(boundary).action
        == ProjectionPickDeferralAction::EvaluateTarget);

    // The executor must never run from the window procedure or an unproven
    // thread, even if every other condition is valid.
    auto wrongThread = deferral;
    wrongThread.executingOnGameTickThread = false;
    deferralDecision = decideProjectionPickDeferral(wrongThread);
    check(deferralDecision.action == ProjectionPickDeferralAction::Drop
        && deferralDecision.reason == ProjectionPickDeferralReason::WrongThread);
    auto windowProc = deferral;
    windowProc.executingFromWindowProc = true;
    deferralDecision = decideProjectionPickDeferral(windowProc);
    check(deferralDecision.action == ProjectionPickDeferralAction::Drop
        && deferralDecision.reason == ProjectionPickDeferralReason::WindowProcThread);

    auto unexpectedOrigin = deferral;
    unexpectedOrigin.requestFromWindowProc = false;
    deferralDecision = decideProjectionPickDeferral(unexpectedOrigin);
    check(deferralDecision.action == ProjectionPickDeferralAction::Drop
        && deferralDecision.reason == ProjectionPickDeferralReason::UnexpectedOrigin);

    auto sessionChanged = deferral;
    sessionChanged.sessionCurrent = false;
    check(decideProjectionPickDeferral(sessionChanged).reason
        == ProjectionPickDeferralReason::SessionChanged);
    auto windowChanged = deferral;
    windowChanged.windowCurrent = false;
    check(decideProjectionPickDeferral(windowChanged).reason
        == ProjectionPickDeferralReason::WindowChanged);
    auto notForeground = deferral;
    notForeground.foregroundGameWindow = false;
    check(decideProjectionPickDeferral(notForeground).reason
        == ProjectionPickDeferralReason::WindowNotForeground);
    auto guiOpened = deferral;
    guiOpened.guiVisible = true;
    check(decideProjectionPickDeferral(guiOpened).reason
        == ProjectionPickDeferralReason::GuiVisible);
    auto companionOpened = deferral;
    companionOpened.companionVisible = true;
    check(decideProjectionPickDeferral(companionOpened).reason
        == ProjectionPickDeferralReason::CompanionVisible);
    auto paused = deferral;
    paused.gameInputEnabled = false;
    check(decideProjectionPickDeferral(paused).reason
        == ProjectionPickDeferralReason::InputDisabled);

    // Every reason has a stable non-empty diagnostic name.
    check(std::string_view{projectionPickDeferralReasonName(
        ProjectionPickDeferralReason::WrongThread)} == "wrong-thread");
    check(std::string_view{projectionPickDeferralReasonName(
        ProjectionPickDeferralReason::WindowProcThread)} == "window-proc-thread");
    check(std::string_view{projectionPickDeferralReasonName(
        ProjectionPickDeferralReason::None)} != "");

    // --- Round 5/6: post-native inventory reconciliation --------------------
    using lholo::place::ProjectionPickAcquireContext;
    using lholo::place::ProjectionPickAcquireOutcome;
    using lholo::place::ProjectionPickInventoryAction;
    using lholo::place::ProjectionPickInventoryContext;
    using lholo::place::decideProjectionPickAcquireOutcome;
    using lholo::place::decideProjectionPickInventoryAction;

    ProjectionPickInventoryContext inventory{};
    inventory.creative = true;
    // Round 6: an absent item in Creative uses the native give-and-refresh
    // route. It is not a fabricated ItemStack; the implementation must still
    // prove the inventory change before reporting success.
    check(decideProjectionPickInventoryAction(inventory)
        == ProjectionPickInventoryAction::AcquireCreative);

    // The same absent item outside Creative stays unsupported.
    inventory.creative = false;
    check(decideProjectionPickInventoryAction(inventory)
        == ProjectionPickInventoryAction::Unsupported);

    // An existing hotbar match is selected directly.
    inventory.creative = true;
    inventory.hotbarSlot = 4;
    check(decideProjectionPickInventoryAction(inventory)
        == ProjectionPickInventoryAction::SelectHotbar);

    // A creative backpack match uses the server-synced swap.
    inventory.hotbarSlot = -1;
    inventory.backpackSlot = 13;
    check(decideProjectionPickInventoryAction(inventory)
        == ProjectionPickInventoryAction::SwapFromBackpack);

    // A noncreative backpack match is not silently swapped by pick block.
    inventory.creative = false;
    check(decideProjectionPickInventoryAction(inventory)
        == ProjectionPickInventoryAction::Unsupported);

    // A native selection/inventory change is never second-guessed.
    inventory.creative = true;
    inventory.nativeChanged = true;
    inventory.hotbarSlot = 4;
    check(decideProjectionPickInventoryAction(inventory)
        == ProjectionPickInventoryAction::None);

    // Out-of-range hotbar matches fall through to the backpack path.
    inventory = ProjectionPickInventoryContext{};
    inventory.creative = true;
    inventory.hotbarSlot = 9;    // backpack index in the hotbar field
    inventory.backpackSlot = 9;
    check(decideProjectionPickInventoryAction(inventory)
        == ProjectionPickInventoryAction::SwapFromBackpack);

    // Invalid fallback slots are rejected rather than guessed.
    inventory = ProjectionPickInventoryContext{};
    inventory.creative = true;
    inventory.hotbarSlot = -2;
    inventory.backpackSlot = 36;
    check(decideProjectionPickInventoryAction(inventory)
        == ProjectionPickInventoryAction::Unsupported);

    // Acquisition requires the exact "nothing matched" state; a negative
    // sentinel other than -1 is still an invalid inventory view.
    inventory = ProjectionPickInventoryContext{};
    inventory.creative = true;
    inventory.hotbarSlot = -2;
    inventory.backpackSlot = -1;
    check(decideProjectionPickInventoryAction(inventory)
        == ProjectionPickInventoryAction::Unsupported);

    // Registry resolution: wall world-state aux 17/257 vs collectible aux 0;
    // exact listed variants win and ambiguous variants must never be guessed.
    using lholo::place::chooseCreativePickRegistryIndex;
    check(chooseCreativePickRegistryIndex(-1,7,7,1,true)==7);
    check(chooseCreativePickRegistryIndex(4,7,7,2,false)==4);
    check(chooseCreativePickRegistryIndex(-1,7,7,2,false)==7);
    check(chooseCreativePickRegistryIndex(-1,-1,7,1,true)==7);
    check(chooseCreativePickRegistryIndex(-1,-1,7,2,true)==-1);
    check(chooseCreativePickRegistryIndex(-1,-1,7,1,false)==-1);
    check(chooseCreativePickRegistryIndex(-1,-1,-1,0,true)==-1);

    // --- Round 6: creative acquisition verification -------------------------
    ProjectionPickAcquireContext acquire{};
    acquire.addReportedSuccess = true;
    acquire.matchingBefore = 0;
    acquire.matchingAfter = 1;
    check(decideProjectionPickAcquireOutcome(acquire)
        == ProjectionPickAcquireOutcome::Verified);

    // Defensive matrix case only: production aborts before adding if any
    // matching stack already exists, so a +1 growth cannot come from merging
    // into a partial stack in the current call path.
    acquire = ProjectionPickAcquireContext{};
    acquire.addReportedSuccess = true;
    acquire.matchingBefore = 5;
    acquire.matchingAfter = 6;
    check(decideProjectionPickAcquireOutcome(acquire)
        == ProjectionPickAcquireOutcome::Verified);

    // No observed change is a genuine no-op, not success.
    acquire = ProjectionPickAcquireContext{};
    acquire.addReportedSuccess = false;
    acquire.matchingBefore = 0;
    acquire.matchingAfter = 0;
    check(decideProjectionPickAcquireOutcome(acquire)
        == ProjectionPickAcquireOutcome::Failed);
    acquire.addReportedSuccess = true;
    check(decideProjectionPickAcquireOutcome(acquire)
        == ProjectionPickAcquireOutcome::Failed);

    // Two new stacks (duplication) are never success.
    acquire = ProjectionPickAcquireContext{};
    acquire.addReportedSuccess = true;
    acquire.matchingBefore = 0;
    acquire.matchingAfter = 2;
    check(decideProjectionPickAcquireOutcome(acquire)
        == ProjectionPickAcquireOutcome::Unexpected);

    // A change without a successful add is not trusted either.
    acquire = ProjectionPickAcquireContext{};
    acquire.addReportedSuccess = false;
    acquire.matchingBefore = 0;
    acquire.matchingAfter = 1;
    check(decideProjectionPickAcquireOutcome(acquire)
        == ProjectionPickAcquireOutcome::Unexpected);

    // Losing matching items is never success.
    acquire = ProjectionPickAcquireContext{};
    acquire.addReportedSuccess = true;
    acquire.matchingBefore = 2;
    acquire.matchingAfter = 1;
    check(decideProjectionPickAcquireOutcome(acquire)
        == ProjectionPickAcquireOutcome::Unexpected);
}

} // namespace lholo::tests
