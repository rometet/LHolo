// One-shot, opt-in material grabbing for the native Bedrock container GUI.
#include "structure/MaterialGrabber.h"
#include "structure/MaterialGrabRules.h"
#include "structure/ClientOnlyGrab.h"
#include "structure/InvisibleContainerRenderContext.h"
#include "structure/InventoryContents.h"
#include "structure/StructureUiState.h"
#include "structure/StructureSession.h"
#include "app/HookLifecycle.h"
#include "app/NativeCallbackBoundary.h"
#include "plugin/LHolo.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/client/gui/screens/controllers/ContainerScreenController.h"
#include "mc/client/gui/screens/controllers/ChestScreenController.h"
#include "mc/world/level/block/actor/BlockActorType.h"
#include "mc/client/gui/screens/ScreenView.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/containers/managers/controllers/ContainerManagerController.h"
#include "mc/world/containers/managers/models/ContainerManagerModel.h"
#include "mc/world/containers/models/ContainerModel.h"
#include "mc/world/containers/controllers/ContainerController.h"
#include "mc/world/containers/models/ContainerCategory.h"
#include "mc/deps/shared_types/legacy/ContainerType.h"
#include "mc/world/item/ItemStack.h"
#include <Windows.h>
#include <atomic>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace lholo::structure::detail {
namespace {
std::atomic_bool available{};
// Cross-thread display gate: no engine pointers are dereferenced through this
// atomic; only exact pointer identity is compared in ScreenView::render.
std::atomic<ScreenController const*> suppressedScreen{};
// The opening-screen constructor runs before any render or onOpen callback.
std::atomic<ScreenController const*> earlyArmedScreen{};
std::atomic<std::uint64_t> suppressionDeadline{};
constexpr std::uint64_t kExitTransitionGuardMs=900;
struct TransferReceipt {
    std::string id, collection;
    int sourceSlot{}, sourceCount{}, inventoryCount{}, attempted{};
    std::uint64_t since{};
};
struct GrabSession {
    ContainerScreenController const* screen{};
    bool armed{}, finished{}, closeIssued{}, firstTickLogged{};
    std::uint64_t openedAt{}, nextAction{}, closeAt{};
    std::optional<TransferReceipt> pending;
};
thread_local GrabSession session;
// The player must explicitly opt in. Regular right-click always works normally.
// Holding Alt while opening the chest/shulker GUI arms ONE collection session.
bool grabChordPressed() noexcept { return clientOnlyGrabChordPressed(); }
bool hasPendingMaterialNeed() {
    // OFF means no automatic material grab at all (not a silent-to-hidden
    // fallback). Native chest interaction remains unchanged.
    if(!clientOnlyGrabEnabled())return false;
    auto const hud=StructureUiState::getInstance().materialHudView();
    return StructureSession::getInstance().loaded() && hud && hud->ready
        && !hud->requirements.empty();
}
void stopSuppression(ContainerScreenController const* expected) {
    auto* pointer=static_cast<ScreenController const*>(expected);
    bool const cleared=suppressedScreen.compare_exchange_strong(
        pointer,nullptr,std::memory_order_acq_rel);
    earlyArmedScreen.compare_exchange_strong(
        pointer,nullptr,std::memory_order_acq_rel);
    if(cleared) suppressionDeadline.store(0,std::memory_order_release);
}
bool supportedContainer(ContainerManagerController const& controller) {
    auto manager=controller.mContainerManagerModel.lock();
    return manager && manager->getContainerType()==SharedTypes::Legacy::ContainerType::Container;
}
void collectOne(ContainerScreenController& screen) {
    if (!session.armed || session.finished) return;
    auto const now=GetTickCount64();
    if (now<session.nextAction) return;
    auto client=ll::service::getClientInstance();
    auto* player=client ? client->getLocalPlayer() : nullptr;
    auto controller=screen.mContainerManagerController.get();
    if (!player || !controller) {
        // Bounded initialization; if the GUI never becomes usable, restore its
        // visibility so the player can exit manually.
        if(now-session.openedAt>1600) {
            session.armed=false;
            stopSuppression(session.screen);
        }
        session.nextAction=now;
        return;
    }
    if(!supportedContainer(*controller)) {
        // Alt used on a furnace/crafting GUI: always hand control back.
        session.armed=false;
        stopSuppression(session.screen);
        return;
    }
    auto& ui=StructureUiState::getInstance();
    auto hud=ui.materialHudView();
    auto loaded=StructureSession::getInstance().loaded();
    if (!loaded || !hud || !hud->ready || hud->requirements.empty()) {
        session.finished=true; return;
    }
    bool complete=true;
    auto inventory=structure::countInventoryItems(*player, &complete);
    if (!complete) { session.finished=true; return; }
    if(session.pending) {
        auto const& receipt=*session.pending;
        auto have=inventory.find(receipt.id);
        int const current=have==inventory.end()?0:have->second;
        auto const& sources=controller->mContainers.get();
        auto src=sources.find(receipt.collection);
        if (src==sources.end() || !src->second) { session.finished=true;return; }
        auto model=src->second->mContainerModel.lock();
        if (!model || receipt.sourceSlot>=model->getContainerSize()) {
            session.finished=true;return;
        }
        auto const& remaining=model->getItemStack(receipt.sourceSlot);
        bool const sourceReduced=remaining.isNull()
            || structure::materialInventoryKey(remaining.getTypeName(),remaining.getAuxValue())!=receipt.id
            || static_cast<int>(remaining.mCount)<=receipt.sourceCount-receipt.attempted;
        bool const inventoryIncreased=static_cast<std::int64_t>(current)>=static_cast<std::int64_t>(receipt.inventoryCount)+receipt.attempted;
        if(sourceReduced && inventoryIncreased) {
            session.pending.reset();
            session.nextAction=now;
        } else if(now-receipt.since>1200) {
            // No verified receipt: do not repeat an ambiguous move.
            session.finished=true;
        }
        if(session.pending || session.finished)return;
    }
    auto budget=computeGrabBudget(hud->requirements,inventory,complete);
    if (budget.empty()) {session.finished=true;return;}
    // Use only the vanilla controller's already-registered auto-place order.
    // Never synthesize an inventory transaction or edit a server container.
    auto const& sources=controller->mContainers.get();
    auto const& orders=screen.mAutoPlaceOrderMap.get();
    for(auto const& [collection, container] : sources) {
        if(!container)continue;
        auto model=container->mContainerModel.lock();
        if(!model || model->mContainerCategory!=ContainerCategory::Default
            || model->getContainerSize()<=0 || model->getContainerSize()>108)continue;
        if (!orders.contains(collection) || orders.at(collection).empty())continue;
        for(int slot=0;slot<model->getContainerSize();++slot) {
            auto const& stack=model->getItemStack(slot);
            if(stack.isNull() || stack.mCount<=0)continue;
            auto id=structure::materialInventoryKey(stack.getTypeName(),stack.getAuxValue());
            int const amount=grabAmountForSlot(budget,id,static_cast<int>(stack.mCount));
            if(!amount)continue;
            int const previous=inventory.contains(id)?inventory.at(id):0;
            int const before=static_cast<int>(stack.mCount);
            LHolo::getInstance().getSelf().getLogger().info("MATERIAL_GRAB_SEND id={} amount={} slot={}",id,amount,slot);
            screen._handleAutoPlace(amount,collection,slot);
            session.pending=TransferReceipt{
                std::move(id),collection,slot,before,previous,
                amount,now
            };
            session.nextAction=now;
            return;
        }
    }
    // No matching accessible stack in this GUI, or no valid vanilla destination.
    session.finished=true;
}
LL_TYPE_INSTANCE_HOOK(MaterialGrabOpenHook,ll::memory::HookPriority::Low,
    ContainerScreenController,&ContainerScreenController::$onOpen,void) {
    app::hook_lifecycle::DetourGuard guard;
    // 26.60 does not export the chest controller constructor. Arm the render
    // suppression before onOpen whenever the container model is already
    // available, so the first UI render cannot expose a transient chest frame.
    // If the model is initialized by origin(), the post-open branch below
    // still suppresses the next render and all subsequent native UI frames.
    auto* native=static_cast<ScreenController const*>(this);
    bool const early=guard && available.load(std::memory_order_acquire)
        && grabChordPressed() && hasPendingMaterialNeed()
        && mContainerManagerController.get()
        && supportedContainer(*mContainerManagerController.get());
    if(early) {
        suppressedScreen.store(native,std::memory_order_release);
        earlyArmedScreen.store(native,std::memory_order_release);
        suppressionDeadline.store(0,std::memory_order_release);
    } else {
        // Clear a retired screen that reused this pointer before any render.
        stopSuppression(this);
    }
    origin();
    if(!guard || !available.load(std::memory_order_acquire))return;
    // Native screen must exist for valid server-authoritative item transfers.
    // It remains completely unrendered during the short collection session.
    bool const armed=(early || grabChordPressed()) && hasPendingMaterialNeed();
    session=GrabSession{this,armed,false,false,false,GetTickCount64(),
        GetTickCount64(),0,{}};
    LHolo::getInstance().getSelf().getLogger().info(
        "MATERIAL_GRAB_OPEN alt={} early={} armed={}",grabChordPressed(),early,armed);
    if(armed) {
        suppressionDeadline.store(0,std::memory_order_release);
        suppressedScreen.store(native,std::memory_order_release);
    } else {
        stopSuppression(this);
    }
    earlyArmedScreen.compare_exchange_strong(
        native,nullptr,std::memory_order_acq_rel);
}
LL_TYPE_INSTANCE_HOOK(MaterialGrabTickHook,ll::memory::HookPriority::Low,
    ContainerScreenController,&ContainerScreenController::$tick,::ui::DirtyFlag) {
    app::hook_lifecycle::DetourGuard guard;
    auto native=origin();
    if(!guard || !available.load(std::memory_order_acquire))return native;
    if(session.screen!=this || !session.armed)return native;
    if(!session.firstTickLogged) {
        session.firstTickLogged=true;
        LHolo::getInstance().getSelf().getLogger().info("MATERIAL_GRAB_FIRST_TICK");
    }
    if(!session.finished) {
        app::invokeNativeCallback([&] {collectOne(*this);},[](char const* reason) noexcept {
            app::reportNativeCallbackFailure("material grab from container",reason);
        });
    }
    if(session.finished && !session.closeIssued) {
        session.closeIssued=true;
        session.closeAt=GetTickCount64();
        LHolo::getInstance().getSelf().getLogger().info("MATERIAL_GRAB_CLOSE_REQUEST");
        // Ask Bedrock to close both the native UI and the server container.
        // Never destroy a screen or manipulate the stack directly in its tick.
        auto client=ll::service::getClientInstance();
        auto* player=client?client->getLocalPlayer():nullptr;
        if(player)player->closeContainerScreen(SharedTypes::Legacy::ContainerType::Container);
        else {session.armed=false;stopSuppression(this);}
        return native;
    }
    if(session.closeIssued && GetTickCount64()-session.closeAt>2400) {
        // Never strand the user inside an invisible native UI on failed close.
        session.armed=false;
        stopSuppression(this);
    }
    return native;
}
// The server still gets a normal chest session, but the window is never drawn.
// Native controller ticks and transfer notifications are deliberately intact.
LL_TYPE_INSTANCE_HOOK(MaterialGrabRenderHook,ll::memory::HookPriority::Low,
    ScreenView,&ScreenView::render,void,UIRenderContext& renderContext) {
    app::hook_lifecycle::DetourGuard guard;
    if(guard && available.load(std::memory_order_acquire)
        && mController.get()==suppressedScreen.load(std::memory_order_acquire)) {
        auto const until=suppressionDeadline.load(std::memory_order_acquire);
        if(until==0 || GetTickCount64()<until) {
            // Keep the native update pipeline, even in final closing frames.
            InvisibleContainerRenderContext displaySink(renderContext);
            origin(displaySink);
            return;
        }
        ScreenController const* expected=mController.get();
        suppressedScreen.compare_exchange_strong(expected,nullptr,
            std::memory_order_acq_rel);
        suppressionDeadline.store(0,std::memory_order_release);
    }
    origin(renderContext);
}
LL_TYPE_INSTANCE_HOOK(MaterialGrabLeaveHook,ll::memory::HookPriority::Low,
    ContainerScreenController,&ContainerScreenController::$onLeave,void) {
    app::hook_lifecycle::DetourGuard guard;
    if(guard && session.screen==this) {
        // onLeave can precede final transition frames.
        auto* pointer=static_cast<ScreenController const*>(this);
        earlyArmedScreen.compare_exchange_strong(
            pointer,nullptr,std::memory_order_acq_rel);
        if(suppressedScreen.load(std::memory_order_acquire)==pointer)
            suppressionDeadline.store(GetTickCount64()+kExitTransitionGuardMs,
                std::memory_order_release);
        session={};
    }
    origin();
}
} // namespace
bool installMaterialGrabberHook() {
    available.store(false,std::memory_order_release);
    if(MaterialGrabOpenHook::hook()!=0) {
        return false;
    }
    if(MaterialGrabTickHook::hook()!=0) {
        MaterialGrabOpenHook::unhook();return false;
    }
    if(MaterialGrabLeaveHook::hook()!=0) {
        MaterialGrabTickHook::unhook();MaterialGrabOpenHook::unhook();
        return false;
    }
    if(MaterialGrabRenderHook::hook()!=0) {
        MaterialGrabLeaveHook::unhook();MaterialGrabTickHook::unhook();
        MaterialGrabOpenHook::unhook();return false;
    }
    available.store(true,std::memory_order_release);
    if(!installClientOnlyGrabHooks()) LHolo::getInstance().getSelf().getLogger().warn(
        "MATERIAL_GRAB_CLIENT_ONLY_HOOKS_UNAVAILABLE: native mode retained");
    return true;
}
bool uninstallMaterialGrabberHook() {
    uninstallClientOnlyGrabHooks();
    available.store(false,std::memory_order_release);
    suppressedScreen.store(nullptr,std::memory_order_release);
    earlyArmedScreen.store(nullptr,std::memory_order_release);
    suppressionDeadline.store(0,std::memory_order_release);
    session={};
    auto d=MaterialGrabRenderHook::unhook();
    auto a=MaterialGrabLeaveHook::unhook();
    auto b=MaterialGrabTickHook::unhook();
    auto c=MaterialGrabOpenHook::unhook();
    return d&&a&&b&&c;
}
}
