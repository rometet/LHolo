// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "place/PlaceHelper.h"
#include "structure/ContainerPreview.h"
#include "ui/BlockIconRuntime.h"
#include "resourcepacks/WorldPackReloadState.h"

#include "app/HookLifecycle.h"
#include "app/NativeCallbackBoundary.h"
#include "i18n/Message.h"
#include "place/PlacementExecutor.h"
#include "place/NativeBuildPolicy.h"
#include "place/PlacementSupportPolicy.h"
#include "place/PlacementState.h"
#include "place/ProjectionPickBlock.h"
#include "place/PlacementRotationDelivery.h"
#include "structure/MaterialGrabber.h"
#include "place/EasyPlaceTelemetry.h"
#include "place/InventorySwapPhases.h"

#include "plugin/LHolo.h"
#include "structure/MaterialTracker.h"
#include "structure/SchematicRuntime.h"
#include "structure/capture/StructureCapture.h"
#include "structure/StructureLoader.h"

#include "ll/api/memory/Hook.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/service/Bedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/gamemode/InteractionResult.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/HandSlot.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Tick.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"
#include "mc/world/level/Level.h"
#include "place/FastPlacementSession.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>

namespace lholo::place {
namespace {

auto& placementState() {
    return detail::PlacementState::getInstance();
}

auto& logger() {
    return LHolo::getInstance().getSelf().getLogger();
}

struct PlaceHookStatus {
    bool update{}, action{}, continuation{};
    bool tick{};
    bool pickBlock{};
    bool manualStart{};
    bool manualUseItem{};
    bool manualStop{};
    bool manualBuild{};
    bool trapdoorUse{};
    bool rotation{};
    bool materialGrab{};
};

PlaceHookStatus gHookStatus;
std::atomic_bool gPlacementHooksReady{};

bool fastMode() {
    return gPlacementHooksReady.load() && fast::hooksReady
        && placementState().easyMultiPlacementActive()
        && !fast::legacy() && !detail::nativeDispatchInProgress();
}

void heldOpportunity(ClientInstance& instance) {
    if (!fastMode() || !fast::held()) return;
    app::invokeNativeCallback([&] {
        auto lease=resourcepacks::state().enter(resourcepacks::Role::Projection);
        if (!lease) return;
        if (auto* p=instance.getLocalPlayer()) fast::opportunity(*p);
    },[](char const* why) noexcept { app::reportNativeCallbackFailure("held placement",why); });
}

// Only run after the real input handler returns. The executor checks the
// tickWorld thread and shares the current Level tick across callbacks.
LL_TYPE_INSTANCE_HOOK(FastUpdateObserver,ll::memory::HookPriority::Normal,ClientInstance,
    &ClientInstance::$update,bool,bool initialized,bool allow) {
    app::hook_lifecycle::DetourGuard guard;
    auto result=origin(initialized,allow);
    if (guard && initialized && allow) heldOpportunity(*this);
    return result;
}
LL_TYPE_INSTANCE_HOOK(FastActionObserver,ll::memory::HookPriority::Normal,ClientInstance,
    &ClientInstance::_tickBuildAction,void,HitResult const& solid,HitResult const& liquid,bool advance) {
    app::hook_lifecycle::DetourGuard guard;
    origin(solid,liquid,advance);
    if (guard) heldOpportunity(*this);
}

enum class FastCall { Start, Build, Use };
thread_local fast::NaturalUse* currentUse{};
thread_local bool forwardedBuild{},forwardedUse{};

// The first native start may synchronously call buildBlock and useItemOn.
// Forward that one chain with the prepared hand. Never call origin twice.
template<class Invoke>
bool routeFast(GameMode& gm,BlockPos const& at,uchar face,HandSlot hand,FastCall call,Invoke invoke,InteractionResult* direct=nullptr,bool* built=nullptr) {
    if (hand!=HandSlot::Mainhand || (!currentUse && !fastMode())) return false;
    auto client=ll::service::getClientInstance();
    auto* p=client ? client->getLocalPlayer() : nullptr;
    if (!p || &gm.mPlayer!=p) return false;
    auto& state=placementState();
    bool const down=(GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    fast::observePhysicalInput(down);
    state.observeEasyMultiPhysicalInput(down);
    if (state.easyMultiPlacementActive()) {
        // Praxis Flexible hooks run first. Once its request is admitted, keep
        // LHolo off the rest of that press and any still-pending quick tap.
        if (state.easyMultiExternalRequestActive()
            || detail::externalRotationPlacementBusy(*p)) {
            fast::resetPress();
            return true;
        }
        if (!state.easyMultiInputActive(down)) {
            // Release terminates an established hold. A genuinely fresh click
            // continues to the same crosshair-target admission as manual mode;
            // its physical release must not decide ownership by itself.
            bool const owned=fast::pressOwned || fast::held();
            fast::release();
            if (owned) return true;
        }
    }
    if (currentUse) {
        if (!fastMode() || at!=currentUse->at || face!=currentUse->face || !fast::held()
            || call==FastCall::Start || (call==FastCall::Build && forwardedUse)) return true;
        bool& sent=call==FastCall::Build ? forwardedBuild : forwardedUse;
        if (std::exchange(sent,true)) return true;
        currentUse->nested=true;
        return false;
    }
    if (!fast::canRoute(*p) || !client->isInGameInputEnabled() || structure::isGuiVisible()) {
        fast::resetPress();
        return false;
    }
    if (fast::pressOwned && !fast::held()) return true;
    // Share manual mode's fresh-target classification. Off-projection input
    // returns to vanilla before the EasyMulti picker or hold can claim it.
    if (!fast::held()
        && detail::manualTargetStatusUnderCrosshair(*p)==detail::ManualTargetStatus::None) {
        fast::release();
        return false;
    }
    // A standalone callback can be the first edge of a physical hold. Keep
    // that hold executable while RMB is down; a released quick tap gets one
    // synchronous opportunity and then stops.
    bool const fresh=!fast::building.exchange(true);
    struct ReleaseSingle {
        bool single;
        ~ReleaseSingle(){ if (single) fast::release(); }
    } release{fresh && !down};
    if (fresh) {
        fast::pressOwned=true;
        ++fast::presses;
    }
    if (!fast::held()) { fast::building=false; return true; }
    auto lease=resourcepacks::state().enter(resourcepacks::Role::Projection);
    if (!lease) { fast::resetPress(); return false; }
    bool handled=true;
    app::invokeNativeCallback([&] {
        fast::NaturalUse use{at,face,call==FastCall::Start,[&] {
            struct Reset { ~Reset(){ currentUse=nullptr; } } reset;
            currentUse=&use;
            forwardedBuild=call==FastCall::Build;
            forwardedUse=call==FastCall::Use;
            return invoke(*p);
        }};
        use.freshPress=fresh;
        if (direct) use.borrowedSlot=p->getSelectedItemSlot();
        fast::opportunity(*p,&use);
        // Target admission above owns fresh on-projection input even when the
        // picker cannot place it. Never replay that input as a vanilla place.
        if (fresh && call!=FastCall::Build && !use.claimed) fast::release();
        if (use.passThrough) { fast::pressOwned=false; fast::release(); handled=false; }
        if (direct && use.rebuilt) *direct=InteractionResult{use.submitted,use.submitted};
        if (built && use.rebuilt) *built=use.submitted;
    },[](char const* why) noexcept { app::reportNativeCallbackFailure("schematic use",why); });
    return handled;
}

void observeFastStopBuild(GameMode& gm) {
    auto client=ll::service::getClientInstance();
    if (!client || client->getLocalPlayer()!=&gm.mPlayer) return;
    bool const down=(GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    fast::observePhysicalInput(down);
    if (!down) fast::release();
}

LL_TYPE_INSTANCE_HOOK(FastContinueObserver,ll::memory::HookPriority::Normal,GameMode,
    &GameMode::$continueBuildBlock,void,BlockPos const& pos,uchar face,HandSlot hand,float scale) {
    app::hook_lifecycle::DetourGuard guard;
    origin(pos,face,hand,scale);
    if (guard && fastMode() && fast::held() && hand==HandSlot::Mainhand) {
        auto client=ll::service::getClientInstance();
        if (client && client->getLocalPlayer()==&mPlayer) {
            auto lease=resourcepacks::state().enter(resourcepacks::Role::Projection);
            if (lease) app::invokeNativeCallback([&]{fast::opportunity(*client->getLocalPlayer());},
                [](char const* why) noexcept {app::reportNativeCallbackFailure("continued use",why);});
        }
    }
}

LL_TYPE_INSTANCE_HOOK(
    LocalPlayerEasyPlaceHook,
    ll::memory::HookPriority::Normal,
    LocalPlayer,
    &LocalPlayer::$tickWorld,
    void,
    ::Tick const& currentTick
) {
    app::hook_lifecycle::DetourGuard guard;
    if (!guard || !gPlacementHooksReady.load(std::memory_order_acquire)) {
        origin(currentTick);
        return;
    }
    // Creative projection Pick Block is deferred to this proven simulation
    // callback. It runs even when no placement mode is active and before the
    // resource-pack lease, because picking must not depend on placement state.
    app::invokeNativeCallback([&] { tickDeferredProjectionPickBlock(*this); },
        [](char const* reason) noexcept {
            app::reportNativeCallbackFailure("deferred projection pick block", reason);
        });
    app::invokeNativeCallback([] { ui::icons::tick(); },
        [](char const* reason) noexcept { app::reportNativeCallbackFailure("block icon tick", reason); });
    auto resourceLease=resourcepacks::state().enter(resourcepacks::Role::Projection);
    if(!resourceLease){structure::container_preview::clear();origin(currentTick);return;}
    app::invokeNativeCallback([&] { structure::container_preview::tick(*this); },
        [](char const* reason) noexcept {
            structure::container_preview::clear();
            app::reportNativeCallbackFailure("container preview tick", reason);
        });
    app::invokeNativeCallback([&] { structure::capture::tick(*this); },
        [](char const* reason) noexcept { app::reportNativeCallbackFailure("capture game tick", reason); });
    app::invokeNativeCallback([&] {
        structure::schematic::tick(*this);
        // The material HUD is not a placement prerequisite. Run Easy Place
        // before material-list refresh/availability work so heavy inventory
        // summaries do not postpone the native per-tick placement decision.
        // Physical mouse state belongs to the game-input Hook boundary. The
        // executor consumes only the resulting logical press state.
        if (placementState().manualMode()
            && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) == 0) {
            placementState().releaseManualPress();
        }
        bool const rightButtonDown=(GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        fast::observePhysicalInput(rightButtonDown);
        placementState().observeEasyMultiPhysicalInput(rightButtonDown);
        if (fast::building) {
            auto client=ll::service::getClientInstance();
            auto* player=client ? client->getLocalPlayer() : nullptr;
            bool const easyMultiReleased=placementState().easyMultiPlacementActive()
                && !placementState().easyMultiInputActive(rightButtonDown);
            bool const external=player && detail::externalRotationPlacementBusy(*player);
            if (!fastMode() || easyMultiReleased || external
                || !client || !client->isInGameInputEnabled()
                || !client->allowPicking() || structure::isGuiVisible()) fast::release();
        }
        detail::tickEasyPlace(*this);
        structure::detail::tickMaterialTracker(*this);
        bool const active=placementState().enabled()
            || placementState().manualMode() || placementState().rangeEnabled();
        if(auto stats=telemetry::counters().snapshotIfDue(GetTickCount64(),active)) {
            using E=telemetry::Event;
            using S=telemetry::Stage;
            logger().info(
                "EASYPLACE_R16_PERF ticks={} auto={} manual={} range={} noTarget={} "
                "noMaterial={} invalidPlan={} cachedPlan={} connectOK={} connectFail={} cellLock={} throttle={} "
                "manualGate={} swaps={} sent={} queued={} rejected={} suppressed={} "
                "stairQueued={} stairPlanFail={} stairSyncDrop={} "
                "swapWait={} hotbarFound={} "
                "usAvgMax[tick]={}/{} usAvgMax[ray]={}/{} usAvgMax[plan]={}/{} "
                "over4ms[tick,ray,plan]={}/{}/{} "
                "nativeAttempt={} nativeTrue={} nativeFalse={} nativeMissing={} "
                "nativeLocalConfirm={} nativeSendObserved={} nativeRejected={} "
                "burstSecond={} burstThird={} burstFourth={} "
                "planOK={} legacy={} noSupport={} nonOpaque={} noStates={} "
                "budgetZero={} auxChanged={} selectedChanged={} equipmentSent={} "
                "equipmentFailed={} selectMismatch={} legacyDeferred={} beforeDispatch={} "
                "aimSel={} aimSwap={} aimUser={} aimEquip={} aimStale={} "
                "aimSelMs[<50,<100,<250,<500,>=500]={}/{}/{}/{}/{} "
                "resume[attempt,ready,cancel,fallback,sync]={}/{}/{}/{}/{} "
                "resumeMs[<10,<25,<50,<100,>=100]={}/{}/{}/{}/{} tickBudget={}",
                stats->count(E::Tick),stats->count(E::Auto),
                stats->count(E::Manual),stats->count(E::Range),
                stats->count(E::NoTarget),stats->count(E::NoMaterial),
                stats->count(E::PlanRejected),stats->count(E::FailedPlanCached),
                stats->count(E::ConnectivityAccepted),stats->count(E::ConnectivityRejected),
                stats->count(E::RecentCellLock),stats->count(E::GlobalInterval),
                stats->count(E::ManualRepeatGate),stats->count(E::SwapRequested),
                stats->count(E::PacketSent),stats->count(E::NativeQueued),
                stats->count(E::DispatchRejected),stats->count(E::Suppressed),
                stats->count(E::StairQueued),stats->count(E::StairPlanRejected),
                stats->count(E::StairRotationDrift),
                stats->count(E::InventorySwapBlocked),
                stats->count(E::InventorySwapResolved),
                stats->averageUs(S::Tick),stats->maximumUs(S::Tick),
                stats->averageUs(S::Ray),stats->maximumUs(S::Ray),
                stats->averageUs(S::Plan),stats->maximumUs(S::Plan),
                stats->above4ms(S::Tick),stats->above4ms(S::Ray),
                stats->above4ms(S::Plan),
                stats->count(E::NativeAttempt),stats->count(E::NativeReturnedTrue),
                stats->count(E::NativeReturnedFalse),stats->count(E::NativeNoGameMode),
                stats->count(E::NativeLocalConfirm),
                stats->count(E::NativeSendObserved),stats->count(E::NativeRejected),
                stats->count(E::BurstSecond),stats->count(E::BurstThird),
                stats->count(E::BurstFourth),
                stats->count(E::PlanAccepted),stats->count(E::CandidateLegacy),
                stats->count(E::CandidateNoSupport),
                stats->count(E::CandidateNonOpaque),
                stats->count(E::CandidateStatesMissing),
                stats->count(E::CountBudgetZero),
                stats->count(E::AuxChanged),
                stats->count(E::SelectedSlotChanged),
                stats->count(E::EquipmentSent),
                stats->count(E::EquipmentFailed),
                stats->count(E::SelectedSlotMismatch),
                stats->count(E::LegacySlotDeferred),
                stats->count(E::BeforeDispatch),
                stats->count(E::AimPreselect),
                stats->count(E::AimPreselectSwap),
                stats->count(E::AimUserOverride),
                stats->count(E::AimEquipmentSynced),
                stats->count(E::AimStackStale),
                stats->aimSelectMs[0],stats->aimSelectMs[1],
                stats->aimSelectMs[2],stats->aimSelectMs[3],
                stats->aimSelectMs[4],
                stats->count(E::InventoryResumeAttempted),
                stats->count(E::InventoryResumeReady),
                stats->count(E::InventoryResumeCanceled),
                stats->count(E::InventoryResumeFallback),
                stats->count(E::InventoryResumeSynchronous),
                stats->resumeMs[0],stats->resumeMs[1],stats->resumeMs[2],
                stats->resumeMs[3],stats->resumeMs[4],
                stats->count(E::PlacementTickBudget)
            );
            logger().info(
                "EASYPLACE_RESUME_REASONS foreign={} reentrant={} duplicate={} partial={} "
                "expired={} owner={} serial={} staleAim={} resource={} lifecycle={} runtime={} "
                "dispatch[sent,queued,rejected]={}/{}/{} nativeSendObserved={}",
                stats->count(E::ResumeForeignThread),stats->count(E::ResumeReentrant),
                stats->count(E::ResumeDuplicate),stats->count(E::ResumePartialImage),
                stats->count(E::ResumeExpired),stats->count(E::ResumeOwnerChanged),
                stats->count(E::ResumeSerialMismatch),stats->count(E::ResumeStaleAim),
                stats->count(E::ResumeResourceUnavailable),stats->count(E::ResumeLifecycleStopped),
                stats->count(E::ResumeRuntimeUnavailable),stats->count(E::ResumeDispatchSent),
                stats->count(E::ResumeDispatchQueued),stats->count(E::ResumeDispatchRejected),
                stats->count(E::ResumeNativeSendObserved)
            );
            // At most eight dirty rows per five-second report. Missing phases
            // stay -1; no player identity, coordinates, stack text or net IDs.
            for (auto const& row : telemetry::swapPhases().drain()) {
                if (!row.serial || !row.dirty) continue;
                auto ms = [&](telemetry::SwapPhase phase) -> long long {
                    auto const at = row.at[static_cast<unsigned>(phase)];
                    return at ? static_cast<long long>(at - row.issue) : -1LL;
                };
                logger().info("EASYPLACE_SWAP_PHASE serial={} slots={}/{} issueMs={} notify/image/ready/select/dispatch/send={}/{}/{}/{}/{}/{} reasons={}",
                    row.serial, row.source, row.target, row.issue,
                    ms(telemetry::SwapPhase::Notification), ms(telemetry::SwapPhase::AfterImage),
                    ms(telemetry::SwapPhase::Ready), ms(telemetry::SwapPhase::Selection),
                    ms(telemetry::SwapPhase::Dispatch), ms(telemetry::SwapPhase::Send), row.reasons);
                logger().info("EASYPLACE_SWAP_RESULT serial={} queued/nativeAttempt/nativeTrue/nativeFalse/localApplied/rejected={}/{}/{}/{}/{}/{} server=NOT_OBSERVED",
                    row.serial, ms(telemetry::SwapPhase::Queued),
                    ms(telemetry::SwapPhase::NativeAttempt), ms(telemetry::SwapPhase::NativeTrue),
                    ms(telemetry::SwapPhase::NativeFalse), ms(telemetry::SwapPhase::LocalApplied),
                    ms(telemetry::SwapPhase::Rejected));
            }
        }
    }, [](char const* reason) noexcept {
        placementState().cancelManualPress();
        app::reportNativeCallbackFailure("game tick", reason);
    });
    origin(currentTick);
}

// The WndProc keeps forwarding middle-click for vanilla targets. Filter its
// native action here, on the game thread, before it changes the selected slot.
LL_TYPE_INSTANCE_HOOK(
    LocalPlayerProjectionPickHook,
    ll::memory::HookPriority::Normal,
    LocalPlayer,
    &LocalPlayer::pickBlock,
    void,
    HitResult const& hit, bool withData
) {
    app::hook_lifecycle::DetourGuard guard;
    bool suppress = false;
    if (guard && gPlacementHooksReady.load(std::memory_order_acquire)) {
        app::invokeNativeCallback(
            [&] { suppress = suppressVanillaProjectionPick(*this, hit); },
            [](char const* reason) noexcept {
                app::reportNativeCallbackFailure("projection pick arbitration", reason);
            });
    }
    if (!suppress) origin(hit, withData);
}

// Returns true when manual mode is on and `gm` belongs to the local player, i.e.
// this is the client-side right-click we should take over. The local-player
// check is essential: the server processes LHolo's own placement through these
// same functions on the ServerPlayer, and that must not be suppressed.
bool isLocalManualBuild(GameMode& gm) {
    if (!gPlacementHooksReady.load(std::memory_order_acquire)) return false;
    if (!placementState().manualMode()) return false;
    auto client = ll::service::getClientInstance();
    auto* localPlayer = client ? client->getLocalPlayer() : nullptr;
    return localPlayer && &gm.mPlayer == static_cast<Player*>(localPlayer);
}

void cancelPendingManualPress() {
    placementState().cancelManualPress();
}

bool aimedBlockAcceptsRightClick(GameMode& gm, BlockPos const& pos) {
    // Defer to Bedrock's official interaction classification so new vanilla and
    // custom interactive blocks do not require an LHolo name allow-list.
    return detail::isInteractivePlacementSupport(gm.mPlayer.getDimensionBlockSource().getBlock(pos));
}

// Manual-mode press edge. If the aimed block is interactive (chest, repeater,
// ...) we let vanilla open/use it. Otherwise we take the right button over: on a
// projection target LHolo places it (from tickEasyPlace), and off-target we block
// the accidental placement and show a one-shot JE-style hint. The vanilla build
// is allowed through only for an explicitly exempt held item.
LL_TYPE_INSTANCE_HOOK(
    GameModeStartBuildHook,
    ll::memory::HookPriority::Normal,
    GameMode,
    &GameMode::$startBuildBlock,
    void,
    ::BlockPos const& pos,
    uchar             face,
    ::HandSlot        handSlot
) {
    app::hook_lifecycle::DetourGuard guard;
    if (!guard) {
        origin(pos, face, handSlot);
        return;
    }
#ifndef LHOLO_FIXTURE_NATIVE_SWAP
    if (routeFast(*this,pos,face,handSlot,FastCall::Start,[&](LocalPlayer&) {
        origin(pos,face,handSlot);
        return true;
    })) return;
#endif
    // A GameMode call made by LHolo's own unified dispatch engine is not the
    // player's right-click. Forward it to vanilla; only player-originated input
    // is taken over by Manual mode.
    if (detail::nativeDispatchInProgress()) {
        origin(pos, face, handSlot);
        return;
    }
    auto resourceLease=resourcepacks::state().enter(resourcepacks::Role::Projection);
    if(!resourceLease){origin(pos,face,handSlot);return;}
    auto const inputEpoch = placementState().manualInputEpoch();
    bool handled{};
    auto const succeeded = app::invokeNativeCallback([&] {
      if (isLocalManualBuild(*this)) {
        if (handSlot != HandSlot::Mainhand) return;
        if (isManualPlacementHeldItemAllowed(mPlayer)) {
            cancelPendingManualPress();
            return;
        }
        if (aimedBlockAcceptsRightClick(*this,pos)) {
            handled=detail::shouldSuppressInteractivePlacementUse(mPlayer,pos,face);
            return;
        }
        auto const targetStatus = detail::manualTargetStatusUnderCrosshair(mPlayer);
        if (targetStatus == detail::ManualTargetStatus::Ready) {
            // A held noninteractive press already belongs to Manual. Keep
            // blocking vanilla repeat placement while that press is active.
            if (!placementState().beginManualPress(GetTickCount64(), inputEpoch)
                && !placementState().manualHeld()) return;
        } else if (targetStatus == detail::ManualTargetStatus::MissingMaterial) {
            cancelPendingManualPress();
            structure::showActionHint(i18n::Message{i18n::TextKey::ActionHintNoMatchingItem});
        } else {
            cancelPendingManualPress();
            structure::showActionHint(
                i18n::Message{i18n::TextKey::ActionHintManualModeBlocked}
            );
        }
        handled = true; // LHolo owns this press; vanilla places nothing.
      }
    }, [](char const* reason) noexcept {
        cancelPendingManualPress();
        app::reportNativeCallbackFailure("manual build press", reason);
    });
    if (succeeded && handled) return;
    // Keep the native origin outside the LHolo exception boundary: an engine
    // exception must never cause the same native action to be replayed.
    origin(pos, face, handSlot);
}

// Right-clicking a floating projection targets air, so Bedrock calls useItem
// instead of startBuildBlock. Capture it only when a floating projection cell is
// under the crosshair; otherwise let vanilla use the item (eat, etc.).
LL_TYPE_INSTANCE_HOOK(
    GameModeUseItemHook,
    ll::memory::HookPriority::Normal,
    GameMode,
    &GameMode::$useItem,
    bool,
    ::ItemStack& item,
    ::HandSlot   handSlot
) {
    app::hook_lifecycle::DetourGuard guard;
    if (!guard) return origin(item, handSlot);
    if (detail::nativeDispatchInProgress()) return origin(item, handSlot);
    auto resourceLease=resourcepacks::state().enter(resourcepacks::Role::Projection);
    if(!resourceLease)return origin(item,handSlot);
    auto const inputEpoch = placementState().manualInputEpoch();
    bool handled{};
    auto const succeeded = app::invokeNativeCallback([&] {
      if (isLocalManualBuild(*this)) {
        if (handSlot == HandSlot::Mainhand && isManualPlacementItemAllowed(item)) {
            cancelPendingManualPress();
            return;
        }
        auto const targetStatus = detail::manualTargetStatusUnderCrosshair(mPlayer);
        if (targetStatus == detail::ManualTargetStatus::None) {
            cancelPendingManualPress();
            return;
        }
        if (targetStatus == detail::ManualTargetStatus::Ready) {
            // Mark the button held so holding right-click over a floating
            // projection keeps placing (the tick's typematic repeat). The tick
            // clears the hold when the right button is actually released.
            (void)placementState().beginManualPress(GetTickCount64(), inputEpoch);
        } else {
            placementState().cancelManualPress();
            structure::showActionHint(
                i18n::Message{i18n::TextKey::ActionHintNoMatchingItem}
            );
        }
        handled = true;
      }
    }, [](char const* reason) noexcept {
        cancelPendingManualPress();
        app::reportNativeCallbackFailure("manual item use", reason);
    });
    if (succeeded && handled) return false;
    return origin(item, handSlot);
}

// Manual-mode release edge: stop the repeat when the button is let go.
LL_TYPE_INSTANCE_HOOK(
    GameModeStopBuildHook,
    ll::memory::HookPriority::Normal,
    GameMode,
    &GameMode::$stopBuildBlock,
    void
) {
    app::hook_lifecycle::DetourGuard guard;
    if (!guard) {
        origin();
        return;
    }
    if (detail::nativeDispatchInProgress()) {
        origin();
        return;
    }
    observeFastStopBuild(*this);
    app::invokeNativeCallback([&] {
        if (isLocalManualBuild(*this)) placementState().releaseManualPress();
    }, [](char const* reason) noexcept {
        app::reportNativeCallbackFailure("manual build release", reason);
    });
    origin();
}

// GameMode::buildBlock is the vanilla continuous-build placement. In manual mode
// we suppress it unless the actual held item is explicitly exempt. Otherwise the
// interact for an interactive block already happened there, and this only ever
// carries a block PLACEMENT, which manual mode blocks. No hint here — the press
// edge shows it once, so holding the button never spams the notification.
LL_TYPE_INSTANCE_HOOK(
    GameModeBuildBlockHook,
    ll::memory::HookPriority::Normal,
    GameMode,
    &GameMode::$buildBlock,
    bool,
    ::BlockPos const& pos,
    uchar             face,
    ::HandSlot        handSlot,
    bool const        isSimTick
) {
    app::hook_lifecycle::DetourGuard guard;
    if (!guard) return origin(pos, face, handSlot, isSimTick);
    bool built=false;
    if (routeFast(*this,pos,face,handSlot,FastCall::Build,[&](LocalPlayer&) {
        built=origin(pos,face,handSlot,isSimTick);
        return built;
    },nullptr,&built)) return built;
    if (detail::nativeDispatchInProgress()) return origin(pos, face, handSlot, isSimTick);
    auto resourceLease=resourcepacks::state().enter(resourcepacks::Role::Projection);
    if(!resourceLease)return origin(pos,face,handSlot,isSimTick);
    bool handled{};
    auto const succeeded = app::invokeNativeCallback([&] {
      if (isLocalManualBuild(*this)) {
        if (handSlot != HandSlot::Mainhand) return;
        if (isManualPlacementHeldItemAllowed(mPlayer)) {
            cancelPendingManualPress();
            return;
        }
        handled = true;
      }
    }, [](char const* reason) noexcept {
        cancelPendingManualPress();
        app::reportNativeCallbackFailure("manual continuous build", reason);
    });
    if (succeeded && handled) return false;
    return origin(pos, face, handSlot, isSimTick);
}

// Preserve ordinary interactions except when an exact adjacent ready ghost
// owns the main-hand use (or the existing freshly placed trapdoor repeat guard).
// Never intercept ServerPlayer, offhand, or LHolo-owned native dispatch.
LL_TYPE_INSTANCE_HOOK(
    GameModeTrapdoorRepeatHook,ll::memory::HookPriority::Normal,GameMode,
    &GameMode::$useItemOn,InteractionResult,
    ItemStack& item,BlockPos const& at,uchar face,Vec3 const& hit,
    HandSlot handSlot,Block const* targetBlock,bool isFirstEvent
) {
    app::hook_lifecycle::DetourGuard guard;
    bool suppress=false;
    InteractionResult result{false,false};
    if (guard && routeFast(*this,at,face,handSlot,FastCall::Use,[&](LocalPlayer&) {
        result=origin(item,at,face,hit,handSlot,targetBlock,isFirstEvent);
        return result.mSuccess;
    },&result)) return result;
    if (guard && placementState().easyMultiMode() && !fast::legacy())
        return origin(item,at,face,hit,handSlot,targetBlock,isFirstEvent);
    if(guard && gPlacementHooksReady.load(std::memory_order_acquire)
        && !detail::nativeDispatchInProgress()) {
        app::invokeNativeCallback([&]{
            auto client=ll::service::getClientInstance();
            if(client && client->isInGameInputEnabled() && client->getLocalPlayer()
                && &mPlayer==static_cast<Player*>(client->getLocalPlayer())) {
                suppress=detail::shouldSuppressRepeatedTrapdoorUse(mPlayer,at,isFirstEvent);
                // A held tool/utility must still be able to interact normally.
                if (!suppress && handSlot==HandSlot::Mainhand && !item.isNull() && item.mBlock) {
                    auto resourceLease=resourcepacks::state().enter(resourcepacks::Role::Projection);
                    if (resourceLease && detail::shouldSuppressInteractivePlacementUse(mPlayer,at,face)) {
                        suppress=true;
                    }
                }
            }
        },[](char const* reason) noexcept {
            app::reportNativeCallbackFailure("assisted interactive use",reason);
        });
    }
    if(suppress)return InteractionResult{true,false};
    return origin(item,at,face,hit,handSlot,targetBlock,isFirstEvent);
}

} // namespace

bool isEnabled() {
    return placementState().enabled();
}

bool isRangeEnabled() {
    return placementState().rangeEnabled();
}

bool isEasyMultiMode() {
    return placementState().easyMultiMode();
}

void setPlacementRadius(int radius) {
    placementState().setRadius(std::clamp(radius, 1, 4));
}

int getPlacementRadius() {
    return placementState().radius();
}

void setEasyPlaceColumnDepth(int depth) {
    placementState().setEasyPlaceColumnDepth(depth);
}

int getEasyPlaceColumnDepth() {
    return placementState().easyPlaceColumnDepth();
}

void setEasyPlaceMaxPerTick(int count) {
    placementState().setEasyPlaceMaxPerTick(count);
}

int getEasyPlaceMaxPerTick() {
    return placementState().easyPlaceMaxPerTick();
}

void setAutoPlacementBreakCooldownSeconds(int seconds) {
    placementState().setAutoPlacementBreakCooldownSeconds(std::clamp(seconds, 0, 60));
}

int getAutoPlacementBreakCooldownSeconds() {
    return placementState().autoPlacementBreakCooldownSeconds();
}

bool isManualMode() {
    return placementState().manualMode();
}

PlacementModes getPlacementModes() {
    return placementState().modes();
}

PlacementMode placementMode() {
    return placementState().placementMode();
}

PlacementMode desiredPlacementMode() {
    return placementState().desiredMode();
}

bool setPlacementMode(PlacementMode mode) {
    auto const previous = placementState().placementMode();
    if (!placementState().setPlacementMode(mode)) return false;
    detail::cancelAllExternalRotationPlacements();
    if (previous == mode) return false;
    fast::resetPress();
    switch (mode) {
    case PlacementMode::Easy:
        logger().info("Easy-place enabled (ordinary single placement)");
        break;
    case PlacementMode::EasyMulti:
        logger().info("High-speed multi-placement Easy Place enabled");
        break;
    case PlacementMode::Range:
        logger().info("Range placement enabled (radius {})", placementState().radius());
        break;
    case PlacementMode::Manual:
        logger().info("Manual placement enabled");
        break;
    case PlacementMode::Off:
        logger().info("Assisted placement disabled");
        break;
    }
    return true;
}

std::optional<PlacementMode> togglePlacementMode(PlacementMode target) {
    auto const next = placementState().toggleMode(target);
    if (!next) return std::nullopt;
    fast::resetPress();
    detail::cancelAllExternalRotationPlacements();
    switch (*next) {
    case PlacementMode::Easy:
        logger().info("Easy-place enabled (ordinary single placement)");
        break;
    case PlacementMode::EasyMulti:
        logger().info("High-speed multi-placement Easy Place enabled");
        break;
    case PlacementMode::Range:
        logger().info("Range placement enabled (radius {})", placementState().radius());
        break;
    case PlacementMode::Manual:
        logger().info("Manual placement enabled");
        break;
    case PlacementMode::Off:
        logger().info("Assisted placement disabled");
        break;
    }
    return next;
}

bool applyPlacementModes(PlacementModes const& modes) {
    auto const previous = placementState().modes();
    if (!placementState().applyModes(modes)) return false;
    detail::cancelAllExternalRotationPlacements();
    auto const current = placementState().modes();
    if (previous.enabled == current.enabled && previous.range == current.range
        && previous.manual == current.manual && previous.multi == current.multi) {
        return true;
    }
    fast::resetPress();
    if (previous.multi != current.multi) {
        logger().info("High-speed multi-placement Easy Place {}",
            current.multi ? "enabled" : "disabled");
    }
    if (previous.enabled != current.enabled && !current.multi) {
        logger().info("Easy-place {}", current.enabled ? "enabled" : "disabled");
    }
    if (previous.range != current.range) {
        if (current.range) logger().info("Range placement enabled (radius {})", placementState().radius());
        else logger().info("Range placement disabled");
    }
    if (previous.manual != current.manual) {
        logger().info("Manual placement {}", current.manual ? "enabled" : "disabled");
    }
    return true;
}

std::vector<std::string> getManualPlacementAllowedItems() {
    return placementState().manualPlacementAllowedItems();
}

bool setManualPlacementAllowedItems(std::vector<std::string> const& items) {
    return placementState().setManualPlacementAllowedItems(items);
}

bool isManualPlacementItemAllowed(ItemStack const& item) {
    return !item.isNull() && placementState().manualPlacementItemAllowed(item.getTypeName());
}

bool isManualPlacementHeldItemAllowed(Player& player) {
    return isManualPlacementItemAllowed(player.getInventory().getItem(player.getSelectedItemSlot()));
}

std::string getAimedProjectedBlockName() {
    return placementState().aimedProjectedBlockName();
}

void resetDimensionSession() {
    fast::building=false; ++fast::presses;
    detail::cancelAllExternalRotationPlacements();
    resetProjectionPickSession();
    placementState().resetDimensionSession();
}

void resetWorldSession() {
    fast::building=false; ++fast::presses;
    detail::cancelAllExternalRotationPlacements();
    resetProjectionPickSession();
    placementState().resetWorldSession();
}

bool restoreDesiredPlacementMode() {
    auto const previous = placementState().placementMode();
    if (!placementState().restoreDesiredMode()) return false;
    detail::cancelAllExternalRotationPlacements();
    auto const current = placementState().placementMode();
    switch (current) {
    case PlacementMode::Easy:
        if (previous != current) logger().info("Easy-place restored after world transition");
        break;
    case PlacementMode::EasyMulti:
        if (previous != current)
            logger().info("High-speed multi-placement Easy Place restored after world transition");
        break;
    case PlacementMode::Range:
        if (previous != current) logger().info("Range placement restored after world transition");
        break;
    case PlacementMode::Manual:
        if (previous != current) logger().info("Manual placement restored after world transition");
        break;
    case PlacementMode::Off:
        break;
    }
    return previous != current;
}

bool placementRuntimeReady() {
    return gPlacementHooksReady.load(std::memory_order_acquire);
}

bool installHook() {
    gPlacementHooksReady.store(false, std::memory_order_release);
    resetProjectionPickSession();
    gHookStatus.tick = LocalPlayerEasyPlaceHook::hook() == 0;
    if (!gHookStatus.tick) {
        logger().error("Failed to install easy-place tick hook");
        return false;
    }
    gHookStatus.manualStart = GameModeStartBuildHook::hook() == 0;
    if (!gHookStatus.manualStart) {
        logger().error("Failed to install required manual-place start hook");
        return false;
    }
    gHookStatus.manualUseItem = GameModeUseItemHook::hook() == 0;
    if (!gHookStatus.manualUseItem) {
        logger().error("Failed to install required manual-place air-use hook");
        return false;
    }
    gHookStatus.manualStop = GameModeStopBuildHook::hook() == 0;
    if (!gHookStatus.manualStop) {
        logger().error("Failed to install required manual-place stop hook");
        return false;
    }
    gHookStatus.manualBuild = GameModeBuildBlockHook::hook() == 0;
    if (!gHookStatus.manualBuild) {
        logger().error("Failed to install required manual-place build hook");
        return false;
    }
    gHookStatus.trapdoorUse=GameModeTrapdoorRepeatHook::hook()==0;
    if(!gHookStatus.trapdoorUse)logger().warn("Assisted trapdoor repeat guard unavailable");
    gHookStatus.pickBlock = LocalPlayerProjectionPickHook::hook() == 0;
    if (!gHookStatus.pickBlock)
        logger().warn("Projection PickBlock arbitration hook unavailable; vanilla picking unchanged");
    gHookStatus.continuation=FastContinueObserver::hook()==0;

    gHookStatus.update=FastUpdateObserver::hook()==0;
    gHookStatus.action=FastActionObserver::hook()==0;
    logger().info("Fast placement hooks update={} action={} continue={} use={}",
        gHookStatus.update,gHookStatus.action,gHookStatus.continuation,gHookStatus.trapdoorUse);
    gHookStatus.rotation=detail::installRotationDeliveryHook();
    if (!gHookStatus.rotation) logger().warn("Placement rotation delivery unavailable; retaining current-facing placement");
    if (!gHookStatus.trapdoorUse || !gHookStatus.rotation)
        logger().warn("Fast placement unavailable without both use and send hooks");
    fast::hooksReady=gHookStatus.trapdoorUse && gHookStatus.rotation;
    gPlacementHooksReady.store(true, std::memory_order_release);
    gHookStatus.materialGrab=structure::detail::installMaterialGrabberHook();
    if (!gHookStatus.materialGrab) logger().warn("Material Grabber hook unavailable; ordinary containers unaffected");
    return true;
}

bool uninstallHook() {
    gPlacementHooksReady.store(false, std::memory_order_release);
    bool ok = true;
    auto remove = [&](bool& installed, auto unhook) {
        if (!installed) return;
        if (unhook()) installed = false;
        else ok = false;
    };
    fast::hooksReady=false;
    fast::resetPress();
    remove(gHookStatus.continuation, [] { return FastContinueObserver::unhook(); });
    remove(gHookStatus.update, [] { return FastUpdateObserver::unhook(); });
    remove(gHookStatus.action, [] { return FastActionObserver::unhook(); });
    remove(gHookStatus.materialGrab, [] { return structure::detail::uninstallMaterialGrabberHook(); });
    remove(gHookStatus.rotation, [] { return detail::uninstallRotationDeliveryHook(); });
    remove(gHookStatus.trapdoorUse, [] { return GameModeTrapdoorRepeatHook::unhook(); });
    remove(gHookStatus.manualBuild, [] { return GameModeBuildBlockHook::unhook(); });
    remove(gHookStatus.manualStop, [] { return GameModeStopBuildHook::unhook(); });
    remove(gHookStatus.manualUseItem, [] { return GameModeUseItemHook::unhook(); });
    remove(gHookStatus.manualStart, [] { return GameModeStartBuildHook::unhook(); });
    remove(gHookStatus.pickBlock, [] { return LocalPlayerProjectionPickHook::unhook(); });
    remove(gHookStatus.tick, [] { return LocalPlayerEasyPlaceHook::unhook(); });
    uninstallProjectionPickSession();
    if (!ok) {
        logger().error("Failed to remove one or more placement hooks; retaining LHolo DLL");
    }
    return ok;
}

} // namespace lholo::place
