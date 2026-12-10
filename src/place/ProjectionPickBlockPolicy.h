// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Pure decision policies for the creative-only "pick the projected ghost"
// middle-click action. Native state access and the actual pick live in
// ProjectionPickBlock.cpp; these headers stay engine-free so the request,
// deferral and eligibility matrices can be tested deterministically.
//
// Round 4 splits the action into two explicit phases:
//   1. The window procedure only records one physical middle-button edge. It
//      never resolves a world/player pointer and never enters native engine
//      code, because the window thread is not proven to own the game simulation
//      and an access violation cannot be caught by C++ try/catch.
//   2. The LocalPlayer tick callback re-validates the same request, window,
//      session, creative/local-player state and visible ghost before one native
//      Pick Block call. Every rejected request is simply forgotten; the real
//      middle-button message was never consumed, so vanilla still owns it.

#pragma once

#include <cstdint>

namespace lholo::place {

// Choose an actual creative registry entry, not a world-state aux value.
// Prefer exact item, then the block's neutral placement item. Only a single
// named collectible variant can serve as the final canonical fallback.
[[nodiscard]] constexpr int chooseCreativePickRegistryIndex(int exact,int neutral,int unique,int namedCount,bool allowUnique) noexcept {
    if(exact>=0)return exact;
    if(neutral>=0)return neutral;
    return allowUnique&&namedCount==1?unique:-1;
}

// ---------------------------------------------------------------------------
// Phase 1: request admission (window procedure, cheap/read-only)
// ---------------------------------------------------------------------------

enum class ProjectionPickRequestAction {
    // Do not record anything. The real window message continues to Minecraft
    // unchanged, which is the vanilla middle-click fallback.
    ForwardToVanilla,
    // Record one physical edge for the next LocalPlayer simulation tick.
    QueueDeferred,
};

struct ProjectionPickRequestContext {
    // One physical middle-button down edge. A held button, key repeat or a
    // tick-driven poll must never create a second request.
    bool middleButtonEdge{};
    bool foregroundGameWindow{};
    // A projection must at least be loaded; the exact visible target is
    // resolved later on the simulation thread.
    bool projectionLoaded{};
    bool projectionVisible{};
    // The BlockSource read hooks that expose the ghost are installed.
    bool runtimeAvailable{};
    bool guiVisible{};
    bool companionVisible{};
    bool hotkeyCaptureActive{};
    // An explicit LHolo middle-button binding owns this press.
    bool middleBoundToHotkey{};
    // A request is already waiting for its tick. Coalesce instead of stacking
    // multiple native picks for one physical press burst.
    bool requestPending{};
};

[[nodiscard]] constexpr ProjectionPickRequestAction decideProjectionPickRequest(
    ProjectionPickRequestContext const& context
) noexcept {
    if (!context.middleButtonEdge || !context.foregroundGameWindow) {
        return ProjectionPickRequestAction::ForwardToVanilla;
    }
    if (!context.projectionLoaded || !context.projectionVisible
        || !context.runtimeAvailable) {
        return ProjectionPickRequestAction::ForwardToVanilla;
    }
    if (context.guiVisible || context.companionVisible
        || context.hotkeyCaptureActive || context.middleBoundToHotkey) {
        return ProjectionPickRequestAction::ForwardToVanilla;
    }
    if (context.requestPending) return ProjectionPickRequestAction::ForwardToVanilla;
    return ProjectionPickRequestAction::QueueDeferred;
}

// ---------------------------------------------------------------------------
// Phase 2a: deferral gate (LocalPlayer tick callback)
// ---------------------------------------------------------------------------

enum class ProjectionPickDeferralAction {
    // Forget the request. The physical press already reached vanilla because
    // the window procedure never consumed it.
    Drop,
    // The request is still the same press in the same session/window on the
    // simulation thread; continue with the visible-target policy.
    EvaluateTarget,
};

enum class ProjectionPickDeferralReason {
    None,
    NoPendingRequest,
    // The request outlived its short validity window (paused game, stalled
    // tick, world transition). Replaying it later would be a stale input.
    StaleRequest,
    // The callback is not the LocalPlayer tick thread. Fail closed before any
    // native call.
    WrongThread,
    // Defensive: the executor must never run inside the window procedure.
    WindowProcThread,
    // Defensive: only a request recorded by the window procedure is valid.
    UnexpectedOrigin,
    // World/dimension reset retired the request.
    SessionChanged,
    WindowChanged,
    WindowNotForeground,
    InputDisabled,
    GuiVisible,
    CompanionVisible,
};

[[nodiscard]] constexpr char const* projectionPickDeferralReasonName(
    ProjectionPickDeferralReason reason
) noexcept {
    switch (reason) {
    case ProjectionPickDeferralReason::None: return "none";
    case ProjectionPickDeferralReason::NoPendingRequest: return "no-request";
    case ProjectionPickDeferralReason::StaleRequest: return "stale-request";
    case ProjectionPickDeferralReason::WrongThread: return "wrong-thread";
    case ProjectionPickDeferralReason::WindowProcThread: return "window-proc-thread";
    case ProjectionPickDeferralReason::UnexpectedOrigin: return "unexpected-origin";
    case ProjectionPickDeferralReason::SessionChanged: return "session-changed";
    case ProjectionPickDeferralReason::WindowChanged: return "window-changed";
    case ProjectionPickDeferralReason::WindowNotForeground: return "window-not-foreground";
    case ProjectionPickDeferralReason::InputDisabled: return "input-disabled";
    case ProjectionPickDeferralReason::GuiVisible: return "gui-visible";
    case ProjectionPickDeferralReason::CompanionVisible: return "companion-visible";
    }
    return "unknown";
}

struct ProjectionPickDeferralContext {
    bool          pending{};
    std::uint64_t ageMs{};
    // Requests older than this are dropped rather than executed late.
    std::uint64_t maxAgeMs{500};
    // True when the request was recorded by the window procedure (production
    // always records true). Execution from that same callback is refused.
    bool requestFromWindowProc{};
    bool executingFromWindowProc{};
    // True only when the local player tick callback is the current execution
    // context and the recorded tick thread matches.
    bool executingOnGameTickThread{};
    bool sessionCurrent{};
    bool windowCurrent{};
    bool foregroundGameWindow{};
    bool gameInputEnabled{};
    bool guiVisible{};
    bool companionVisible{};
};

struct ProjectionPickDeferralDecision {
    ProjectionPickDeferralAction action{ProjectionPickDeferralAction::Drop};
    ProjectionPickDeferralReason reason{ProjectionPickDeferralReason::NoPendingRequest};
};

[[nodiscard]] constexpr ProjectionPickDeferralDecision decideProjectionPickDeferral(
    ProjectionPickDeferralContext const& context
) noexcept {
    using Action = ProjectionPickDeferralAction;
    using Reason = ProjectionPickDeferralReason;
    if (!context.pending) return {Action::Drop, Reason::NoPendingRequest};
    // Thread and re-entrancy checks come before any further engine state is
    // read: a request must only ever execute on the proven simulation callback.
    if (context.executingFromWindowProc) {
        return {Action::Drop, Reason::WindowProcThread};
    }
    if (!context.requestFromWindowProc) {
        return {Action::Drop, Reason::UnexpectedOrigin};
    }
    if (!context.executingOnGameTickThread) return {Action::Drop, Reason::WrongThread};
    if (context.ageMs > context.maxAgeMs) return {Action::Drop, Reason::StaleRequest};
    if (!context.sessionCurrent) return {Action::Drop, Reason::SessionChanged};
    if (!context.windowCurrent) return {Action::Drop, Reason::WindowChanged};
    if (!context.foregroundGameWindow) return {Action::Drop, Reason::WindowNotForeground};
    if (context.guiVisible) return {Action::Drop, Reason::GuiVisible};
    if (context.companionVisible) return {Action::Drop, Reason::CompanionVisible};
    if (!context.gameInputEnabled) return {Action::Drop, Reason::InputDisabled};
    return {Action::EvaluateTarget, Reason::None};
}

// ---------------------------------------------------------------------------
// Phase 2b: visible-target / authorization policy (LocalPlayer tick callback)
// ---------------------------------------------------------------------------

enum class ProjectionPickBlockAction {
    // Leave the press to vanilla. The real window message was never consumed,
    // so this is the ordinary middle-click fallback.
    ForwardToVanilla,
    // The crosshair is on one visible projected ghost in ordinary reach and
    // the native creative pick action may run on this simulation callback.
    NativePick,
};

struct ProjectionPickBlockContext {
    // One physical press -> one action. A held button, a synthetic repeat or a
    // tick-driven poll must never re-enter the native pick.
    bool middleButtonEdge{};
    bool creative{};
    bool gameInputEnabled{};
    // The projection is loaded, visible, in the current world/dimension and the
    // BlockSource virtual-world hook/driver needed by the native pick is ready.
    bool projectionAvailable{};
    bool runtimeAvailable{};
    // The ordinary crosshair ray resolved to a missing projection cell, with no
    // real block or closer entity in front of it, and that cell is in reach.
    bool targetIsVisibleGhost{};
    bool targetInReach{};
    bool entityBeforeTarget{};
    // The ghost's block resolves to an inventory item through the existing
    // block -> item rules; unsupported/block-only forms must fall through.
    bool itemMappingSupported{};
    bool guiVisible{};
    bool companionVisible{};
    bool hotkeyCaptureActive{};
    // A configured LHolo/middle-button binding owns this key press. Explicit
    // bindings win over the contextual pick action.
    bool middleBoundToHotkey{};
};

[[nodiscard]] constexpr ProjectionPickBlockAction decideProjectionPickBlock(
    ProjectionPickBlockContext const& context
) noexcept {
    if (!context.middleButtonEdge) return ProjectionPickBlockAction::ForwardToVanilla;
    if (!context.creative || !context.gameInputEnabled) {
        return ProjectionPickBlockAction::ForwardToVanilla;
    }
    if (!context.runtimeAvailable || !context.projectionAvailable) {
        return ProjectionPickBlockAction::ForwardToVanilla;
    }
    if (context.guiVisible || context.companionVisible
        || context.hotkeyCaptureActive || context.middleBoundToHotkey) {
        return ProjectionPickBlockAction::ForwardToVanilla;
    }
    if (!context.targetIsVisibleGhost || !context.targetInReach
        || context.entityBeforeTarget) {
        return ProjectionPickBlockAction::ForwardToVanilla;
    }
    if (!context.itemMappingSupported) {
        return ProjectionPickBlockAction::ForwardToVanilla;
    }
    return ProjectionPickBlockAction::NativePick;
}

// ---------------------------------------------------------------------------
// Phase 2c: post-native inventory reconciliation (round 5)
// ---------------------------------------------------------------------------
//
// The round-4/5 live logs showed the native LocalPlayer::pickBlock call
// returning normally (ghost read observed) but the selected slot staying
// unchanged for an item absent from the whole inventory. The native call
// remains the primary action. If it produced no observable inventory/selection
// change, a matching stack already in the hotbar is selected through the
// verified PlayerInventory::selectSlot path, and a matching backpack stack is
// moved into the hotbar through the same server-synced exchange used for
// placement. When genuinely Creative and no matching stack exists anywhere,
// use a balanced native legacy creative inventory transaction. The observed
// local result is not proof of server acceptance.

enum class ProjectionPickInventoryAction {
    // The native pick changed the selection/inventory, or no fallback applies.
    None,
    // A matching item is already in the hotbar: select that exact slot.
    SelectHotbar,
    // A matching item exists in the backpack: request the normal swap into a
    // hotbar slot, then select it.
    SwapFromBackpack,
    // Nothing matched anywhere in Creative: acquire the resolved block item
    // through a balanced native legacy creative transaction.
    AcquireCreative,
    // No matching item is present and acquisition is not allowed (not Creative,
    // or the fallback indices were invalid). Do not fabricate a stack; report
    // the outcome explicitly.
    Unsupported,
};

struct ProjectionPickInventoryContext {
    // True when the native pick produced the desired visible result: after the
    // call the selected slot holds the picked item and either the selection
    // changed/acquired it or its matching stack count grew. A slot change to an
    // unrelated item is NOT success and must not suppress the fallback.
    bool nativeChanged{};
    bool creative{};
    // First matching hotbar (0..8) / backpack (9..35) slot, or -1.
    int hotbarSlot{-1};
    int backpackSlot{-1};
};

[[nodiscard]] constexpr ProjectionPickInventoryAction
decideProjectionPickInventoryAction(
    ProjectionPickInventoryContext const& context
) noexcept {
    if (context.nativeChanged) return ProjectionPickInventoryAction::None;
    if (context.hotbarSlot >= 0 && context.hotbarSlot < 9) {
        return ProjectionPickInventoryAction::SelectHotbar;
    }
    if (context.creative && context.backpackSlot >= 9
        && context.backpackSlot < 36) {
        return ProjectionPickInventoryAction::SwapFromBackpack;
    }
    // Acquisition is only the "nothing matched anywhere" branch. Invalid slot
    // indices are not treated as absence; they stay unsupported so a caller bug
    // or a wrong inventory view cannot silently spawn an item.
    if (context.creative && context.hotbarSlot == -1
        && context.backpackSlot == -1) {
        return ProjectionPickInventoryAction::AcquireCreative;
    }
    return ProjectionPickInventoryAction::Unsupported;
}

// ---------------------------------------------------------------------------
// Phase 2d: creative acquisition verification (round 6)
// ---------------------------------------------------------------------------
//
// The native creative transaction helper returns a boolean, but the review requires
// the actual inventory to prove the result. The caller snapshots the matching
// item count before and after; this pure decision classifies the observed
// change. "Verified" means exactly one item appeared. Production aborts before
// adding when any match already exists, so the +1-growth case is a defensive
// matrix case rather than a path that can merge into a partial stack. Two or
// more new matches are never treated as success, and a change without a
// successful add is never trusted.

struct ProjectionPickAcquireContext {
    // The native creative transaction completed and the local slot matched.
    bool addReportedSuccess{};
    int  matchingBefore{};
    int  matchingAfter{};
};

enum class ProjectionPickAcquireOutcome {
    // No matching item appeared: a genuine no-op.
    Failed,
    // Exactly one matching item appeared and the add reported success.
    Verified,
    // An unexpected change: items were lost, duplicated, or appeared without a
    // successful add. Never select or report this as success.
    Unexpected,
};

[[nodiscard]] constexpr ProjectionPickAcquireOutcome
decideProjectionPickAcquireOutcome(
    ProjectionPickAcquireContext const& context
) noexcept {
    if (context.matchingBefore < 0 || context.matchingAfter < 0) {
        return ProjectionPickAcquireOutcome::Unexpected;
    }
    if (context.matchingAfter < context.matchingBefore) {
        return ProjectionPickAcquireOutcome::Unexpected;
    }
    if (context.matchingAfter == context.matchingBefore) {
        return ProjectionPickAcquireOutcome::Failed;
    }
    if (!context.addReportedSuccess) {
        return ProjectionPickAcquireOutcome::Unexpected;
    }
    if (context.matchingAfter == context.matchingBefore + 1) {
        return ProjectionPickAcquireOutcome::Verified;
    }
    return ProjectionPickAcquireOutcome::Unexpected;
}

[[nodiscard]] constexpr char const* projectionPickAcquireOutcomeName(
    ProjectionPickAcquireOutcome outcome
) noexcept {
    switch (outcome) {
    case ProjectionPickAcquireOutcome::Failed: return "no-op";
    case ProjectionPickAcquireOutcome::Verified: return "verified";
    case ProjectionPickAcquireOutcome::Unexpected: return "unexpected";
    }
    return "unknown";
}

} // namespace lholo::place
