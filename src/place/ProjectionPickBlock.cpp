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

#include "place/ProjectionPickBlock.h"
#include "place/ProjectionPickBlockPolicy.h"
#include "place/ProjectionPickTarget.h"

#include "app/NativeCallbackBoundary.h"
#include "block/BlockPlacementRules.h"
#include "overlay/CompanionBridge.h"
#include "plugin/LHolo.h"
#include "projection/Projection.h"
#include "projection/ProjectionPickWorld.h"
#include "projection/hooks/ProjectionGameHooks.h"
#include "projection/world/ProjectionVirtualWorld.h"
#include "structure/StructureLoader.h"
#include "structure/StructureSession.h"

#include "ll/api/mod/NativeMod.h"
#include "ll/api/service/Bedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/network/PacketSender.h"
#include "mc/network/packet/InventoryTransactionPacket.h"
#include "mc/world/ContainerID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/PlayerInventory.h"
#include "mc/world/inventory/transaction/ComplexInventoryTransaction.h"
#include "mc/world/inventory/transaction/InventoryAction.h"
#include "mc/world/inventory/transaction/InventorySource.h"
#include "mc/world/inventory/transaction/InventorySourceType.h"
#include "mc/world/inventory/transaction/InventoryTransaction.h"
#include "mc/world/inventory/transaction/InventoryTransactionManager.h"
#include "mc/world/inventory/network/ItemStackNetManagerClient.h"
#include "mc/world/inventory/transaction/InventoryTransactionItemGroup.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/ItemInstance.h"
#include "mc/world/item/registry/CreativeItemEntry.h"
#include "mc/world/item/registry/CreativeItemRegistry.h"
#include "mc/world/item/registry/ItemRegistryRef.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/GameType.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"

#include <Windows.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace lholo::place {
namespace {

auto& logger() {
    return LHolo::getInstance().getSelf().getLogger();
}

// A request is only valid for this long. The game tick normally consumes it
// within one 50 ms tick; the window covers a stalled tick without allowing a
// press to execute after a pause or a world transition.
constexpr std::uint64_t kPickRequestMaxAgeMs = 500;
// Do not record another request while one is already waiting for its tick.
// Two presses inside one tick coalesce to one native action.
struct PendingPickRequest {
    std::uintptr_t window{};
    std::uint64_t  requestedAt{};
    std::uint64_t  serial{};
    std::uint64_t  session{};
    std::uint32_t  windowThread{};
    bool           fromWindowProc{};
};

std::mutex          gRequestMutex;
PendingPickRequest  gPendingRequest;
std::uint64_t       gNextRequestSerial{};
std::atomic_uint32_t gTickThread{};
std::atomic_uint64_t gSessionEpoch{1};
std::atomic_bool     gWrongTickThreadReported{};
// True only on the stack of requestCreativeProjectionPickBlock(); the executor
// refuses to run in that context even if a future refactor calls it directly.
thread_local bool tInsideWindowProcRequest{};
thread_local bool tInsideDeferredNativePick{};

void forwardRequest(PendingPickRequest const& request, char const* reason,
                    std::uint64_t ageMs) {
    logger().info(
        "PICKBLOCK_FORWARD reason={} serial={} ageMs={} wndThread={} tickThread={}",
        reason, request.serial, ageMs,
        static_cast<unsigned>(request.windowThread),
        static_cast<unsigned>(gTickThread.load(std::memory_order_acquire))
    );
}

bool sameFloat(float value) {
    return std::isfinite(value);
}

// Immutable per-slot view used only for before/after diagnostics and native
// change detection. It never holds a native ItemStack pointer across the call.
struct PickSlotState {
    int         aux{-1};
    int         count{};
    std::string name;

    bool operator==(PickSlotState const&) const = default;
};
using PickInventorySnapshot = std::array<PickSlotState, 36>;

PickInventorySnapshot snapshotPickInventory(Player& player) {
    PickInventorySnapshot result{};
    auto& inventory = player.getInventory();
    for (int slot = 0; slot < 36; ++slot) {
        auto const& item = inventory.getItem(slot);
        if (item.isNull() || item.mCount == 0) continue;
        result[static_cast<std::size_t>(slot)] = {
            item.getIdAux(), static_cast<int>(item.mCount), item.getTypeName()
        };
    }
    return result;
}

struct PickInventoryMatches {
    int hotbarSlot{-1};
    int backpackSlot{-1};
};

bool matchesPickItem(ItemStack const& item, ItemStack const& exactWant,
                     ItemStack const& neutralWant) {
    if (item.isNull() || item.mCount == 0) return false;
    auto match = [&](ItemStack const& wanted) {
        if (wanted.isNull() || item.getTypeName() != wanted.getTypeName()) return false;
        auto const& name = wanted.getTypeName();
        return name == "minecraft:piston" || name == "minecraft:sticky_piston"
            || item.getIdAux() == wanted.getIdAux();
    };
    return match(exactWant) || match(neutralWant);
}

bool matchesPickSnapshot(PickSlotState const& slot, ItemStack const& exactWant,
                         ItemStack const& neutralWant) {
    if (slot.aux < 0 || slot.count <= 0) return false;
    auto match = [&](ItemStack const& wanted) {
        if (wanted.isNull() || slot.name != wanted.getTypeName()) return false;
        return slot.name == "minecraft:piston" || slot.name == "minecraft:sticky_piston"
            || slot.aux == wanted.getIdAux();
    };
    return match(exactWant) || match(neutralWant);
}

int pickMatchingTotal(PickInventorySnapshot const& snapshot,
                      ItemStack const& exactWant, ItemStack const& neutralWant) {
    int total{};
    for (auto const& slot : snapshot) {
        if (matchesPickSnapshot(slot, exactWant, neutralWant)) total += slot.count;
    }
    return total;
}

bool pickSelectionMatches(PickInventorySnapshot const& snapshot, int selected,
                          ItemStack const& exactWant, ItemStack const& neutralWant) {
    if (selected < 0 || selected >= 9) return false;
    return matchesPickSnapshot(
        snapshot[static_cast<std::size_t>(selected)], exactWant, neutralWant);
}

PickInventoryMatches findPickInventoryMatches(
    Player& player, ItemStack const& exactWant, ItemStack const& neutralWant
) {
    PickInventoryMatches result{};
    auto& inventory = player.getInventory();
    auto const selected = player.getSelectedItemSlot();
    if (selected >= 0 && selected < 9
        && matchesPickItem(inventory.getItem(selected), exactWant, neutralWant)) {
        result.hotbarSlot = selected;
    }
    for (int slot = 0; slot < 9 && result.hotbarSlot < 0; ++slot) {
        if (matchesPickItem(inventory.getItem(slot), exactWant, neutralWant)) {
            result.hotbarSlot = slot;
        }
    }
    for (int slot = 9; slot < 36 && result.backpackSlot < 0; ++slot) {
        if (matchesPickItem(inventory.getItem(slot), exactWant, neutralWant)) {
            result.backpackSlot = slot;
        }
    }
    return result;
}

// Same verified path used by placement: the plain Player::setSelectedSlot setter
// can silently do nothing on 26.60, while PlayerInventory::selectSlot updates
// the field getSelectedItemSlot() actually reads.
bool selectPickHotbarSlot(LocalPlayer& player, int slot) {
    if (slot < 0 || slot >= 9) return false;
    if (player.getSelectedItemSlot() == slot) return true;
    auto const& supplies = player.mInventory.get();
    if (!supplies || !supplies->selectSlot(slot, ContainerID::Inventory)) {
        return false;
    }
    return player.getSelectedItemSlot() == slot;
}

int choosePickHotbarTarget(Player& player) {
    auto& inventory = player.getInventory();
    auto const selected = player.getSelectedItemSlot();
    if (selected >= 0 && selected < 9 && inventory.getItem(selected).isNull()) {
        return selected;
    }
    for (int slot = 0; slot < 9; ++slot) {
        if (inventory.getItem(slot).isNull()) return slot;
    }
    return selected;
}

// NormalTransaction exchange used by the proven placement inventory path.
// Both slots are described, so the server's item-stack-net bookkeeping stays
// consistent. This is a request, not a local inventory mutation.
bool sendPickInventorySwap(int fromSlot, int toSlot, ItemStack const& fromItem,
                           ItemStack const& toItem) {
    auto transaction = ComplexInventoryTransaction::fromType(
        ComplexInventoryTransaction::Type::NormalTransaction, InventoryTransaction{}
    );
    if (!transaction) return false;
    auto& invTx = transaction->mTransaction.get();
    InventorySource const source{
        InventorySourceType::ContainerInventory,
        ContainerID::Inventory,
        InventorySource::InventorySourceFlags::NoFlag
    };
    invTx.addAction(InventoryAction{source, static_cast<uint>(fromSlot), fromItem, toItem});
    invTx.addAction(InventoryAction{source, static_cast<uint>(toSlot), toItem, fromItem});
    InventoryTransactionPacket packet(
        InventoryTransactionPacketPayload(std::move(transaction), true)
    );
    auto client = ll::service::getClientInstance();
    if (!client) return false;
    client->getPacketSender().sendToServer(packet);
    return true;
}

// Resolve a collectible stack from the actual creative registry. A projected
// wall's connection bits (e.g. aux 17/257) and piston facing are world state,
// not creative inventory variants. Never guess between multiple listed variants.
ItemStack resolveCreativePickItem(LocalPlayer& player, ItemStack const& exact,
                                  ItemStack const& neutral, bool canonicalPiston) {
    bool const exactValid=block::hasUsableItem(exact),neutralValid=block::hasUsableItem(neutral);
    if(!exactValid&&!neutralValid)return {};
    auto const* registry=player.getLevel().getItemRegistry().getCreativeItemRegistry().get();
    if(!registry)return {};
    auto const& entries=registry->mCreativeItems.get();
    int exactIndex=-1,neutralIndex=-1,uniqueIndex=-1,namedCount=0;
    auto const& name=exactValid?exact.getTypeName():neutral.getTypeName();
    bool const sameName=exactValid&&neutralValid&&exact.getTypeName()==neutral.getTypeName();
    for(std::size_t i=0;i<entries.size();++i){
        auto const& candidate=entries[i].mItemInstance.get();
        if(candidate.isNull())continue;
        auto const candidateName=candidate.getTypeName();
        if(candidateName==name){++namedCount;uniqueIndex=static_cast<int>(i);}
        if(exactValid&&candidateName==exact.getTypeName()&&candidate.getAuxValue()==exact.getAuxValue()&&exactIndex<0)exactIndex=static_cast<int>(i);
        if(neutralValid&&candidateName==neutral.getTypeName()&&candidate.getAuxValue()==neutral.getAuxValue()&&neutralIndex<0)neutralIndex=static_cast<int>(i);
    }
    auto const index=chooseCreativePickRegistryIndex(exactIndex,neutralIndex,uniqueIndex,namedCount,canonicalPiston||sameName);
    if(index<0)return {};
    auto const& match=entries[static_cast<std::size_t>(index)].mItemInstance.get();
    ItemStack result{};
    result.reinit(match.getTypeName(),1,match.getAuxValue());
    if(!block::hasUsableItem(result)||result.getTypeName()!=match.getTypeName()||result.getAuxValue()!=match.getAuxValue()){
        logger().warn("PICKBLOCK_REGISTRY_RESOLVE_FAILED name={} registryAux={} actualAux={}",match.getTypeName(),match.getAuxValue(),result.getAuxValue());return {};
    }
    logger().info("PICKBLOCK_REGISTRY_RESOLVED name={} requestedAux={} registryAux={}",name,exactValid?exact.getAuxValue():neutral.getAuxValue(),result.getAuxValue());
    return result;
}

// The native setter records the container action in the legacy transaction.
 // Creative give/take balances that action, rather than relying on a client
 // inventory refresh to grant an item on the server.
bool giveCreativePick(LocalPlayer& player, ItemStack const& item) {
    auto fail = [&](char const* reason) {
        logger().warn("PICKBLOCK_LEGACY_REJECT reason={} item={} aux={}",
            reason, item.getTypeName(), item.getAuxValue());
        return false;
    };
    if (player.getPlayerGameType() != GameType::Creative || !block::hasUsableItem(item))
        return false;
    auto& transaction = player.mTransactionManager.get();
    auto* base = player.mItemStackNetManager.get();
    if (!base) return fail("manager-missing");
    if (!base->mIsEnabled) return fail("manager-disabled");
    if (!base->mIsClientSide) return fail("manager-not-client");
    if (transaction.mCurrentTransaction.get()) return fail("transaction-busy");
    if (static_cast<ItemStackNetManagerClient*>(base)->mRequest.get()) return fail("request-busy");
    auto const& supplies = player.mInventory.get();
    if (!supplies) return fail("supplies-missing");
    if (supplies->mSelectedContainerId != ContainerID::Inventory) {
        logger().warn("PICKBLOCK_LEGACY_CONTAINER selected={}",
            static_cast<int>(supplies->mSelectedContainerId));
        return fail("selected-container");
    }
    auto const* registry = player.getLevel().getItemRegistry().getCreativeItemRegistry().get();
    if (!registry) return fail("creative-registry-missing");
    bool listed = false;
    int namedEntries = 0;
    int firstNamedAux = -1;
    for (auto const& entry : registry->mCreativeItems.get()) {
        auto const& candidate = entry.mItemInstance.get();
        if (candidate.isNull() || candidate.getTypeName() != item.getTypeName()) continue;
        ++namedEntries;
        if (firstNamedAux < 0) firstNamedAux = candidate.getAuxValue();
        if (candidate.getAuxValue() == item.getAuxValue()) { listed = true; break; }
    }
    if (!listed) {
        logger().warn("PICKBLOCK_LEGACY_REGISTRY size={} nameMatches={} firstAux={} wantedAux={}",
            registry->mCreativeItems.get().size(), namedEntries, firstNamedAux, item.getAuxValue());
        return fail("creative-item-not-listed");
    }
    auto& inventory = player.getInventory();
    int const slot = choosePickHotbarTarget(player);
    // Select BEFORE the give, as the vanilla creative pick route does.
    // Do not give into an arbitrary backpack slot: the server can refuse it.
    if (slot < 0 || slot >= 9 || !selectPickHotbarSlot(player, slot)) return fail("slot-selection");
    ItemStack const old = inventory.getItem(slot);
    {
        auto scope = base->_tryBeginClientLegacyTransactionRequest();
        if (!base->mLegacyTransactionRequestId->mRawId) return fail("legacy-scope");
        inventory.$setItem(slot, item);
        if (!transaction.mCurrentTransaction.get()) {
            // No native container action: do not send an unmatched creative action.
            return fail("setter-no-transaction");
        }
        logger().info("PICKBLOCK_LEGACY_STAGE stage=container-recorded slot={}", slot);
        InventorySource const creative{
            InventorySourceType::CreativeInventory, ContainerID::None,
            InventorySource::InventorySourceFlags::NoFlag};
        transaction.addAction(InventoryAction{creative, 1U, item, ItemStack{}}, false);
        if (!old.isNull())
            transaction.addAction(InventoryAction{creative, 0U, ItemStack{}, old}, false);
        if (transaction.mCurrentTransaction.get()) player.updateInventoryTransactions();
    }
    if (transaction.mCurrentTransaction.get()) return fail("transaction-unbalanced");
    auto const& actual = inventory.getItem(slot);
    if (actual.isNull() || actual.getTypeName() != item.getTypeName()
        || actual.getAuxValue() != item.getAuxValue()
        || static_cast<int>(actual.mCount) != static_cast<int>(item.mCount))
        return fail("local-image-mismatch");
    logger().info("PICKBLOCK_LEGACY_STAGE stage=local-verified slot={}", slot);
    return true;
}

std::string pickItemSummary(ItemStack const& item) {
    if (item.isNull()) return "<none>";
    return item.getTypeName() + " aux=" + std::to_string(item.getIdAux())
        + " count=" + std::to_string(static_cast<int>(item.mCount));
}

} // namespace

bool requestCreativeProjectionPickBlock(std::uintptr_t gameWindow, bool foregroundGameWindow) {
    // This function is called from the window procedure. It deliberately does
    // not touch ClientInstance, LocalPlayer, BlockSource, HitResult or any
    // world state: the window thread is not proven to own the simulation, and
    // an access violation here would crash before the tick can defer safely.
    tInsideWindowProcRequest = true;
    struct WindowProcReset {
        ~WindowProcReset() { tInsideWindowProcRequest = false; }
    } reset;

    auto const& session = structure::detail::StructureSession::getInstance();
    ProjectionPickRequestContext context{};
    context.middleButtonEdge = true;
    context.foregroundGameWindow = foregroundGameWindow;
    context.projectionLoaded = session.hasLoaded();
    context.projectionVisible = session.visible();
    context.runtimeAvailable = projection::detail::projectionBlockQueryHookActive();
    context.guiVisible = structure::isGuiVisible();
    context.companionVisible = overlay::companion::isVisible();
    context.hotkeyCaptureActive = structure::isHotkeyCaptureActive();
    context.middleBoundToHotkey = structure::isMouseHotkeyBound(VK_MBUTTON);

    std::lock_guard lock(gRequestMutex);
    context.requestPending = gPendingRequest.window != 0;
    if (decideProjectionPickRequest(context) != ProjectionPickRequestAction::QueueDeferred) {
        return false;
    }

    gPendingRequest = PendingPickRequest{
        gameWindow,
        GetTickCount64(),
        ++gNextRequestSerial,
        gSessionEpoch.load(std::memory_order_acquire),
        GetCurrentThreadId(),
        true,
    };
    logger().debug(
        "PICKBLOCK_REQUEST serial={} window=0x{:X} wndThread={} session={}",
        gPendingRequest.serial, static_cast<std::uint64_t>(gameWindow),
        static_cast<unsigned>(gPendingRequest.windowThread),
        static_cast<std::uint64_t>(gPendingRequest.session)
    );
    return true;
}

bool suppressVanillaProjectionPick(LocalPlayer& player, HitResult const& hit) {
    if (tInsideDeferredNativePick || tInsideWindowProcRequest
        || gTickThread.load(std::memory_order_acquire) != GetCurrentThreadId()
        || !projection::detail::projectionBlockQueryHookActive()
        || structure::isGuiVisible() || overlay::companion::isVisible()
        || structure::isHotkeyCaptureActive() || structure::isMouseHotkeyBound(VK_MBUTTON))
        return false;
    if (hit.mType != HitResultType::Tile) return false;
    auto const target = visibleProjectionPickTarget(player);
    if (!target || !target->block || target->cell == hit.mBlock) return false;

    auto const eye = player.getEyePos();
    auto distance = [&](Vec3 const& pos) {
        auto const x = pos.x - eye.x, y = pos.y - eye.y, z = pos.z - eye.z;
        return std::sqrt(x*x + y*y + z*z);
    };
    auto const ghostDistance = distance(target->clickPos);
    auto const realDistance = distance(hit.mPos);
    if (!std::isfinite(ghostDistance) || !std::isfinite(realDistance)) return false;
    // An indirect feet pick is not the crosshair hit; it must not win over
    // the visible ghost either. Direct hits must actually lie farther away.
    if (!hit.mIndirectHit && !(ghostDistance + 0.001f < realDistance)) return false;
    logger().info("PICKBLOCK_SUPPRESS_VANILLA ghost=({},{},{}) real=({},{},{}) ghostDistance={} realDistance={} indirect={}",
        target->cell.x, target->cell.y, target->cell.z,
        hit.mBlock.x, hit.mBlock.y, hit.mBlock.z,
        ghostDistance, realDistance, hit.mIndirectHit);
    return true;
}

void tickDeferredProjectionPickBlock(LocalPlayer& player) {
    auto const currentThread = GetCurrentThreadId();
    if (gTickThread.load(std::memory_order_acquire) == 0) {
        // First observed simulation callback: this is the only thread allowed
        // to execute the deferred native pick.
        gTickThread.store(currentThread, std::memory_order_release);
    }
    bool const onGameTickThread =
        gTickThread.load(std::memory_order_acquire) == currentThread
        && !tInsideWindowProcRequest;

    PendingPickRequest request{};
    {
        std::lock_guard lock(gRequestMutex);
        if (gPendingRequest.window == 0) return;
        request = gPendingRequest;
        gPendingRequest = {};
    }

    auto const ageMs = GetTickCount64() - request.requestedAt;
    auto const reject = [&](char const* reason) {
        forwardRequest(request, reason, ageMs);
    };

    if (!onGameTickThread) {
        if (!gWrongTickThreadReported.exchange(true)) {
            logger().error(
                "PICKBLOCK_THREAD_MISMATCH expected={} actual={} inWindowProc={}; "
                "deferred creative pick disabled for this request",
                static_cast<unsigned>(gTickThread.load(std::memory_order_acquire)),
                static_cast<unsigned>(currentThread),
                tInsideWindowProcRequest
            );
        }
        reject("wrong-thread");
        return;
    }

    auto const hwnd = reinterpret_cast<HWND>(request.window);
    ProjectionPickDeferralContext deferral{};
    deferral.pending = true;
    deferral.ageMs = ageMs;
    deferral.maxAgeMs = kPickRequestMaxAgeMs;
    deferral.requestFromWindowProc = request.fromWindowProc;
    deferral.executingFromWindowProc = tInsideWindowProcRequest;
    deferral.executingOnGameTickThread = onGameTickThread;
    deferral.sessionCurrent = request.session == gSessionEpoch.load(std::memory_order_acquire);
    deferral.windowCurrent = hwnd && IsWindow(hwnd) != FALSE;
    deferral.foregroundGameWindow = deferral.windowCurrent
        && GetForegroundWindow() == hwnd;
    deferral.guiVisible = structure::isGuiVisible();
    deferral.companionVisible = overlay::companion::isVisible();
    auto client = ll::service::getClientInstance();
    deferral.gameInputEnabled = client && client->isInGameInputEnabled();

    auto const deferralDecision = decideProjectionPickDeferral(deferral);
    if (deferralDecision.action != ProjectionPickDeferralAction::EvaluateTarget) {
        reject(projectionPickDeferralReasonName(deferralDecision.reason));
        return;
    }

    auto* localPlayer = client ? client->getLocalPlayer() : nullptr;
    if (!localPlayer || localPlayer != &player) {
        reject("local-player-changed");
        return;
    }

    // Resolve the visible ghost only here, on the simulation callback. The
    // target is a single crosshair cell; no floor band, hidden column or range
    // scan can widen it.
    auto const target = visibleProjectionPickTarget(player);
    ProjectionPickBlockContext context{};
    context.middleButtonEdge = true;
    context.creative = player.getPlayerGameType() == GameType::Creative;
    context.gameInputEnabled = client->isInGameInputEnabled();
    context.projectionAvailable = target.has_value();
    context.runtimeAvailable = projection::detail::projectionBlockQueryHookActive();
    context.targetIsVisibleGhost = target.has_value();
    context.guiVisible = structure::isGuiVisible();
    context.companionVisible = overlay::companion::isVisible();
    context.hotkeyCaptureActive = structure::isHotkeyCaptureActive();
    context.middleBoundToHotkey = structure::isMouseHotkeyBound(VK_MBUTTON);

    if (target) {
        Vec3 const eye = player.getEyePos();
        float const reach = player.getPickRange();
        float const dx = eye.x - target->clickPos.x;
        float const dy = eye.y - target->clickPos.y;
        float const dz = eye.z - target->clickPos.z;
        context.targetInReach = std::sqrt(dx * dx + dy * dy + dz * dz) <= reach + 0.001f;
        context.itemMappingSupported = target->block
            && block::resolvePlacementItem(*target->block).valid;

        auto const& latest = client->getLatestHitResult();
        if (latest.mType == HitResultType::Entity) {
            // The projection ray deliberately ignores entities. Preserve the
            // vanilla entity crosshair whenever the entity is in front.
            float const ex = eye.x - latest.mPos.x;
            float const ey = eye.y - latest.mPos.y;
            float const ez = eye.z - latest.mPos.z;
            context.entityBeforeTarget =
                std::sqrt(ex * ex + ey * ey + ez * ez) + 0.001f
                < std::sqrt(dx * dx + dy * dy + dz * dz);
        }
    }

    if (decideProjectionPickBlock(context) != ProjectionPickBlockAction::NativePick) {
        logger().info(
            "PICKBLOCK_FORWARD reason=policy creative={} input={} reach={} entity={} "
            "mapping={} ghost={} runtime={} gui={} capture={} bound={} serial={}",
            context.creative, context.gameInputEnabled, context.targetInReach,
            context.entityBeforeTarget, context.itemMappingSupported,
            context.targetIsVisibleGhost, context.runtimeAvailable,
            context.guiVisible || context.companionVisible,
            context.hotkeyCaptureActive, context.middleBoundToHotkey, request.serial
        );
        return;
    }

    auto const cell = target->cell;
    auto const face = target->face;
    auto const clickPos = target->clickPos;
    if (face >= 6 || !sameFloat(clickPos.x) || !sameFloat(clickPos.y)
        || !sameFloat(clickPos.z)) {
        reject("invalid-target-geometry");
        return;
    }
    // Copy the name now; the Block pointer stays valid through the captured
    // world snapshot below, but diagnostics must never dereference it later.
    std::string const blockName = target->block ? target->block->getTypeName()
                                                : std::string{"<unknown>"};
    auto const expectedBlock = target->block;

    auto world = projection::captureProjectionPickWorld(player);
    if (!world) {
        reject("world-unavailable");
        return;
    }
    // The visible target and the captured view must agree. This also proves
    // that the Block pointer belongs to the lookup kept alive by `world`.
    bool const targetOwnedByWorld = expectedBlock
        && world->lookup->blockAt(std::tuple{cell.x, cell.y, cell.z}) == expectedBlock;
    if (!targetOwnedByWorld) {
        reject("world-changed-after-target");
        return;
    }

    Vec3 const eye = player.getEyePos();
    Vec3 const rawDir = player.getViewVector(1.0f);
    float const length = std::sqrt(
        rawDir.x * rawDir.x + rawDir.y * rawDir.y + rawDir.z * rawDir.z);
    if (length <= 0.0f) {
        reject("invalid-view-vector");
        return;
    }
    Vec3 const dir{rawDir.x / length, rawDir.y / length, rawDir.z / length};

    // Construct the hit result from known fields only. Reusing the live game
    // HitResult could carry an entity weak reference/AABB whose lifetime is
    // unrelated to this deferred call.
    HitResult hit{};
    hit.mType = HitResultType::Tile;
    hit.mBlock = cell;
    hit.mFacing = face;
    hit.mPos = clickPos;
    hit.mStartPos = eye;
    hit.mRayDir = dir;
    hit.mIsHitLiquid = false;
    hit.mLiquidFacing = 0;
    hit.mIndirectHit = false;

    // Compile-time signature ownership: this fails to build if the installed
    // LeviLamina 26.60.8 header changes LocalPlayer::pickBlock. The function is
    // a non-virtual imported engine symbol; no ABI cast or vtable index is used.
    using NativePickBlockSignature = void (LocalPlayer::*)(HitResult const&, bool);
    NativePickBlockSignature const nativePickBlock = &LocalPlayer::pickBlock;

    // Round 5: record the exact item the visible ghost represents and the
    // inventory state before the native call. The native pick remains primary;
    // this snapshot lets the post-call reconciliation prove whether it actually
    // changed the selected slot or any stack, instead of treating a normal
    // return as user-visible success.
    // Piston facing is world state, never a collectible inventory variant.
    bool const piston = blockName == "minecraft:piston" || blockName == "minecraft:sticky_piston";
    ItemStack pickExact = target->block
        ? (piston ? block::makePlacementItem(*target->block)
                  : block::makeManualPlacementItem(*target->block)) : ItemStack{};
    ItemStack pickNeutral = target->block
        ? block::makePlacementItem(*target->block) : ItemStack{};
    // Keep the resolved collectible separate from world-state matching.
    // A successful registry lookup is the only admissible creative give item.
    auto const collectible=resolveCreativePickItem(player,pickExact,pickNeutral,piston);
    if(block::hasUsableItem(collectible)) {
        pickExact=collectible;
        if(piston)pickNeutral=collectible;
    }
    auto const beforeSnapshot = snapshotPickInventory(player);
    int const selectedBefore = player.getSelectedItemSlot();
    auto const beforeMatches = findPickInventoryMatches(player, pickExact, pickNeutral);
    ItemStack const* heldBefore = selectedBefore >= 0 && selectedBefore < 9
        ? &player.getInventory().getItem(selectedBefore) : nullptr;
    logger().info(
        "PICKBLOCK_INVENTORY phase=before serial={} selected={} held={} "
        "want={} exact={} neutral={} hotbarMatch={} backpackMatch={}",
        request.serial, selectedBefore,
        heldBefore ? pickItemSummary(*heldBefore) : std::string{"<none>"},
        blockName, pickItemSummary(pickExact), pickItemSummary(pickNeutral),
        beforeMatches.hotbarSlot, beforeMatches.backpackSlot
    );

    auto const substitutionsBefore =
        projection::detail::tessellationSubstitutionCount();
    int const matchingBefore =
        pickMatchingTotal(beforeSnapshot, pickExact, pickNeutral);
    auto const started = std::chrono::steady_clock::now();
    bool nativeRan{};
    std::string failure{"none"};
    PickInventorySnapshot afterSnapshot{};
    int selectedAfter = selectedBefore;
    bool nativeChanged{};
    PickInventoryMatches afterMatches{};

    logger().info(
        "PICKBLOCK_PRE serial={} cell=({},{},{}) block={} face={} "
        "selectedBefore={} tickThread={} windowThread={} ageMs={}",
        request.serial, cell.x, cell.y, cell.z, blockName,
        static_cast<unsigned>(face), selectedBefore,
        static_cast<unsigned>(currentThread),
        static_cast<unsigned>(request.windowThread), ageMs
    );

    bool const invoked = projection::withProjectionPickWorld(*world, [&] {
        // The call must still target the same local creative player and world.
        auto const liveClient = ll::service::getClientInstance();
        if (!liveClient || liveClient->getLocalPlayer() != &player
            || player.getPlayerGameType() != GameType::Creative) {
            failure = "player-changed-before-native";
            return;
        }
        nativeRan = true;
        logger().info(
            "PICKBLOCK_NATIVE cell=({},{},{}) block={} face={} "
            "symbol=LocalPlayer::pickBlock(HitResult const&,bool) "
            "withData=0 creative=1 selectedBefore={}",
            cell.x, cell.y, cell.z, blockName,
            static_cast<unsigned>(face), selectedBefore
        );
        {
            struct OwnedPickScope {
                OwnedPickScope() { tInsideDeferredNativePick = true; }
                ~OwnedPickScope() { tInsideDeferredNativePick = false; }
            } ownedPick;
            (player.*nativePickBlock)(hit, false);
        }
        selectedAfter = player.getSelectedItemSlot();
        afterSnapshot = snapshotPickInventory(player);
        afterMatches = findPickInventoryMatches(player, pickExact, pickNeutral);
        // Only a change to the picked item counts as native success. A slot
        // change to an unrelated stack (for example the real support behind a
        // ghost) must not suppress the supported fallback below.
        int const matchingAfter =
            pickMatchingTotal(afterSnapshot, pickExact, pickNeutral);
        bool const selectionAcquired = selectedAfter != selectedBefore
            && pickSelectionMatches(afterSnapshot, selectedAfter,
                                    pickExact, pickNeutral)
            && !pickSelectionMatches(beforeSnapshot, selectedBefore,
                                     pickExact, pickNeutral);
        bool const itemAppeared = matchingAfter > matchingBefore;
        bool const targetSelectedAfter = pickSelectionMatches(
            afterSnapshot, selectedAfter, pickExact, pickNeutral);
        nativeChanged = targetSelectedAfter
            && (selectionAcquired || itemAppeared);
        ItemStack const* heldAfter = selectedAfter >= 0 && selectedAfter < 9
            ? &player.getInventory().getItem(selectedAfter) : nullptr;
        logger().info(
            "PICKBLOCK_INVENTORY phase=after serial={} selected={} held={} "
            "matchingBefore={} matchingAfter={} hotbarMatch={} backpackMatch={} "
            "selectedChanged={} nativeChanged={}",
            request.serial, selectedAfter,
            heldAfter ? pickItemSummary(*heldAfter) : std::string{"<none>"},
            matchingBefore, matchingAfter,
            afterMatches.hotbarSlot, afterMatches.backpackSlot,
            selectedAfter != selectedBefore, nativeChanged
        );
        auto const elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - started).count();
        auto const substitutionsAfter =
            projection::detail::tessellationSubstitutionCount();
        logger().info(
            "PICKBLOCK_POST cell=({},{},{}) block={} selectedAfter={} "
            "ghostReads={} elapsedUs={} selectedChanged={} inventoryChanged={} "
            "matchingBefore={} matchingAfter={} nativeChanged={} "
            "hotbarMatch={} backpackMatch={}",
            cell.x, cell.y, cell.z, blockName,
            selectedAfter,
            substitutionsAfter - substitutionsBefore,
            static_cast<long long>(elapsedUs),
            selectedAfter != selectedBefore,
            afterSnapshot != beforeSnapshot,
            matchingBefore, matchingAfter, nativeChanged,
            afterMatches.hotbarSlot, afterMatches.backpackSlot
        );
        if (substitutionsAfter == substitutionsBefore) {
            // The native call returned normally but never read the ghost
            // through the scoped region. The marker is evidence that the
            // native pick could not resolve the ghost item; the supported
            // selection/swap/creative-acquire reconciliation below still runs
            // from the separately resolved block item, so this is not by
            // itself an item-invention path.
            logger().warn(
                "PICKBLOCK_NOSUB cell=({},{},{}) native call observed no virtual "
                "block read; verify the local BlockSource identity",
                cell.x, cell.y, cell.z
            );
        }
    });

    if (!invoked) {
        reject("world-scope-unavailable");
        return;
    }
    if (!nativeRan) {
        reject(failure.c_str());
        return;
    }

    // Round 5: the native call returning normally is not proof that the player
    // can see the pick. Reconcile the actual inventory/selection and use only
    // the supported selection/swap fallbacks. Never fabricate an ItemStack.
    bool const creative = player.getPlayerGameType() == GameType::Creative;
    ProjectionPickInventoryContext inventoryContext{};
    inventoryContext.nativeChanged = nativeChanged;
    inventoryContext.creative = creative;
    inventoryContext.hotbarSlot = afterMatches.hotbarSlot;
    inventoryContext.backpackSlot = afterMatches.backpackSlot;
    switch (decideProjectionPickInventoryAction(inventoryContext)) {
    case ProjectionPickInventoryAction::None:
        logger().info(
            "PICKBLOCK_RESULT result=native-changed serial={} selected={} item={}",
            request.serial, selectedAfter, blockName
        );
        return;
    case ProjectionPickInventoryAction::SelectHotbar: {
        int const slot = afterMatches.hotbarSlot;
        bool const alreadyHeld = slot == selectedAfter;
        bool const selected = selectPickHotbarSlot(player, slot);
        logger().info(
            "PICKBLOCK_SELECT slot={} selectedBefore={} selectedAfter={} "
            "alreadyHeld={} verified={} item={}",
            slot, selectedAfter, player.getSelectedItemSlot(), alreadyHeld,
            selected, blockName
        );
        if (!selected) {
            logger().warn(
                "PICKBLOCK_SELECT_FAILED slot={} item={} native=no-change",
                slot, blockName
            );
        }
        return;
    }
    case ProjectionPickInventoryAction::SwapFromBackpack: {
        int const sourceSlot = afterMatches.backpackSlot;
        auto& inventory = player.getInventory();
        auto const& sourceItem = inventory.getItem(sourceSlot);
        if (sourceSlot < 9 || sourceSlot >= 36
            || !matchesPickItem(sourceItem, pickExact, pickNeutral)) {
            logger().warn(
                "PICKBLOCK_UNSUPPORTED reason=backpack-source-changed slot={} item={}",
                sourceSlot, blockName
            );
            return;
        }
        int const targetSlot = choosePickHotbarTarget(player);
        auto const& targetItem = inventory.getItem(targetSlot);
        if (!sendPickInventorySwap(
                sourceSlot, targetSlot, sourceItem, targetItem)) {
            logger().warn(
                "PICKBLOCK_SWAP_FAILED source={} target={} item={}",
                sourceSlot, targetSlot, blockName
            );
            return;
        }
        // Select the destination immediately so the picked item is held as soon
        // as the server-synced exchange becomes visible locally. Never place or
        // use it from the still-empty slot in this tick.
        bool const selected = selectPickHotbarSlot(player, targetSlot);
        logger().info(
            "PICKBLOCK_SWAP source={} target={} selected={} verified={} item={} "
            "state=server-requested",
            sourceSlot, targetSlot, player.getSelectedItemSlot(), selected, blockName
        );
        return;
    }
    case ProjectionPickInventoryAction::AcquireCreative: {
        // Use a balanced native legacy creative transaction for absent items.
        // Local inventory growth is not proof of server acceptance.
        auto const liveClient = ll::service::getClientInstance();
        if (!creative || !liveClient || liveClient->getLocalPlayer() != &player
            || player.getPlayerGameType() != GameType::Creative) {
            logger().warn(
                "PICKBLOCK_ACQUIRE_FAILED reason=not-creative serial={} item={}",
                request.serial, blockName
            );
            return;
        }
        ItemStack acquireItem = collectible;
        if (!block::hasUsableItem(acquireItem)) {
            logger().warn(
                "PICKBLOCK_ACQUIRE_FAILED reason=no-resolved-item serial={} item={}",
                request.serial, blockName
            );
            return;
        }
        acquireItem.mCount = 1;

        auto const acquireBeforeSnapshot = snapshotPickInventory(player);
        int const acquireBeforeCount = pickMatchingTotal(
            acquireBeforeSnapshot, pickExact, pickNeutral);
        if (acquireBeforeCount != 0) {
            // Another path supplied the item between the post-native snapshot
            // and this branch. Do not add a duplicate; leave the state to the
            // next press/fallback instead of guessing.
            logger().warn(
                "PICKBLOCK_ACQUIRE_FAILED reason=inventory-changed-before-add "
                "serial={} item={} matchingBefore={}",
                request.serial, blockName, acquireBeforeCount
            );
            return;
        }

        logger().info(
            "PICKBLOCK_ACQUIRE serial={} item={} resolved={} before={} "
            "state=creative-legacy",
            request.serial, blockName, pickItemSummary(acquireItem),
            acquireBeforeCount
        );
        bool const addReportedSuccess = giveCreativePick(player, acquireItem);
        auto const acquireAfterSnapshot = snapshotPickInventory(player);
        int const acquireAfterCount = pickMatchingTotal(
            acquireAfterSnapshot, pickExact, pickNeutral);
        auto const acquiredMatches = findPickInventoryMatches(
            player, pickExact, pickNeutral);
        ProjectionPickAcquireContext acquireContext{};
        acquireContext.addReportedSuccess = addReportedSuccess;
        acquireContext.matchingBefore = acquireBeforeCount;
        acquireContext.matchingAfter = acquireAfterCount;
        auto const acquireOutcome =
            decideProjectionPickAcquireOutcome(acquireContext);
        logger().info(
            "PICKBLOCK_ACQUIRE serial={} item={} before={} after={} "
            "addReported={} outcome={} hotbarMatch={} backpackMatch={} "
            "state=legacy-local-verified",
            request.serial, blockName, acquireBeforeCount, acquireAfterCount,
            addReportedSuccess,
            projectionPickAcquireOutcomeName(acquireOutcome),
            acquiredMatches.hotbarSlot, acquiredMatches.backpackSlot
        );
        if (acquireOutcome != ProjectionPickAcquireOutcome::Verified) {
            logger().warn(
                "PICKBLOCK_ACQUIRE_FAILED reason={} serial={} item={} "
                "before={} after={} addReported={} creative={}",
                projectionPickAcquireOutcomeName(acquireOutcome),
                request.serial, blockName, acquireBeforeCount,
                acquireAfterCount, addReportedSuccess, creative
            );
            return;
        }

        if (acquiredMatches.hotbarSlot >= 0 && acquiredMatches.hotbarSlot < 9) {
            int const slot = acquiredMatches.hotbarSlot;
            bool const selected = selectPickHotbarSlot(player, slot);
            logger().info(
                "PICKBLOCK_ACQUIRE_SELECT slot={} selectedAfter={} "
                "verified={} item={} serial={} state=legacy-local-verified",
                slot, player.getSelectedItemSlot(), selected, blockName,
                request.serial
            );
            if (!selected) {
                logger().warn(
                    "PICKBLOCK_ACQUIRE_SELECT_FAILED slot={} item={} serial={}",
                    slot, blockName, request.serial
                );
            }
            return;
        }
        if (acquiredMatches.backpackSlot >= 9
            && acquiredMatches.backpackSlot < 36) {
            int const sourceSlot = acquiredMatches.backpackSlot;
            auto& inventory = player.getInventory();
            auto const& sourceItem = inventory.getItem(sourceSlot);
            if (!matchesPickItem(sourceItem, pickExact, pickNeutral)) {
                logger().warn(
                    "PICKBLOCK_ACQUIRE_SWAP_FAILED reason=source-changed "
                    "source={} item={} serial={}",
                    sourceSlot, blockName, request.serial
                );
                return;
            }
            int const targetSlot = choosePickHotbarTarget(player);
            auto const& targetItem = inventory.getItem(targetSlot);
            if (!sendPickInventorySwap(
                    sourceSlot, targetSlot, sourceItem, targetItem)) {
                logger().warn(
                    "PICKBLOCK_ACQUIRE_SWAP_FAILED reason=send source={} "
                    "target={} item={} serial={}",
                    sourceSlot, targetSlot, blockName, request.serial
                );
                return;
            }
            bool const selected = selectPickHotbarSlot(player, targetSlot);
            logger().info(
                "PICKBLOCK_ACQUIRE_SWAP source={} target={} selected={} "
                "verified={} item={} serial={} state=server-requested",
                sourceSlot, targetSlot, player.getSelectedItemSlot(),
                selected, blockName, request.serial
            );
            return;
        }
        logger().warn(
            "PICKBLOCK_ACQUIRE_FAILED reason=no-slot-after-add serial={} "
            "item={} after={}",
            request.serial, blockName, acquireAfterCount
        );
        return;
    }
    case ProjectionPickInventoryAction::Unsupported:
        logger().info(
            "PICKBLOCK_UNSUPPORTED reason=creative-acquire-not-allowed "
            "serial={} item={} selected={} hotbarMatch={} backpackMatch={} "
            "creative={} native=no-change",
            request.serial, blockName, selectedAfter,
            afterMatches.hotbarSlot, afterMatches.backpackSlot, creative
        );
        return;
    }
}

void cancelPendingProjectionPickBlock() {
    std::lock_guard lock(gRequestMutex);
    gPendingRequest = {};
}

void resetProjectionPickSession() {
    {
        std::lock_guard lock(gRequestMutex);
        gPendingRequest = {};
    }
    gSessionEpoch.fetch_add(1, std::memory_order_acq_rel);
}

void uninstallProjectionPickSession() {
    resetProjectionPickSession();
    gTickThread.store(0, std::memory_order_release);
    gWrongTickThreadReported.store(false, std::memory_order_release);
}

} // namespace lholo::place
