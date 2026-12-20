#include "place/PlacementRotationDelivery.h"
#include "place/PlacementExecutor.h"
#include "place/NativeBuildRouting.h"
#include "place/HotbarPolicy.h"
#include "place/PlacementSupportPolicy.h"
#include "place/ExternalRotationDeliveryPolicy.h"
#include "place/ForwardedOrientationProof.h"
#include "place/LocalPlacementRotation.h"
#include "place/FlexiblePlacementBridge.h"
#include "place/PlacementState.h"
#include "place/EasyPlaceTelemetry.h"
#include "place/InventorySwapPhases.h"
#include "place/NativeInventorySwap.h"
#include "app/HookLifecycle.h"
#include "app/NativeCallbackBoundary.h"
#include "projection/Projection.h"
#include "structure/StructureLoader.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ClientThreadExecutor.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/entity/components/PackedItemUseLegacyInventoryTransaction.h"
#include "mc/network/LoopbackPacketSender.h"
#include "mc/network/packet/InventoryTransactionPacketPayload.h"
#include "mc/network/packet/InventoryTransactionPacket.h"
#include "mc/network/packet/MobEquipmentPacket.h"
#include "mc/network/packet/LegacySetSlot.h"
#include "mc/network/packet/PlayerAuthInputPacket.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/HandSlot.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Tick.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/inventory/transaction/ComplexInventoryTransaction.h"
#include "mc/world/inventory/transaction/InventoryAction.h"
#include "mc/world/inventory/transaction/InventoryTransactionItemGroup.h"
#include "mc/world/inventory/transaction/ItemUseInventoryTransaction.h"
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>

namespace lholo::place::detail {
namespace {
// Bounded per-session diagnostic. Never runs on the inactive frame path.
void traceFlexibleDelivery(char const* format, ...) noexcept {
    static std::atomic_uint records{};
    if (records.fetch_add(1,std::memory_order_relaxed) >= 512) return;
    auto* file = std::fopen("./mods/LHolo/flexible-placement-trace.log", "ab");
    if (!file) return;
    std::fprintf(file,"%llu ",GetTickCount64());
    va_list args; va_start(args,format); std::vfprintf(file,format,args); va_end(args);
    std::fputc('\n',file); std::fclose(file);
}
struct PendingRotation {
    LocalPlayer* player;
    std::thread::id thread;
    std::uint64_t epoch,expires;
    BlockPos cell;
    std::int64_t cellKey;
    unsigned ghostId;
    int slot;
    ItemStack item;
    float pitch,yaw;
    bool requireNativeRotationSync{};
    std::unique_ptr<InventoryTransactionPacketPayload> payload;
    bool external{};
    BlockPos support{};
    std::uint32_t targetBlockId{};
    uchar face{};
    std::uint64_t ownerToken{};
    std::uint64_t ownerEpoch{};
    std::uint64_t worldGeneration{};
    int dimension{};
    std::uint32_t flags{};
    float maxPickRange{};
    bool airTarget{};
    ExternalRotationWarmup warmup{};
    std::optional<DoorPlacementPlan> door{};
    bool strictStair{};
    bool requiresSneak{};
    bool explicitRotation{true};
    bool requireVisibility{};
    std::uint64_t session{};
    ClientInstance* placementClient{};
    PacketSender* placementSender{};
    std::optional<std::uint64_t> sneakPrimeTick{};
    void const* placementWorld{};
    int placementDimension{};
    std::uint64_t inventorySwapSerial{}; // timing only; never authorizes delivery
};
struct PendingNativeBuild {
    LocalPlayer* player{};
    std::thread::id thread;
    std::uint64_t epoch{};
    std::uint64_t expires{};
    std::uint64_t serial{}; // unique queued owner, not a millisecond timestamp
    NativeBuildRequest request;
    unsigned rotationPrimes{};
    bool waitNextAuth{};
};
std::mutex pendingMutex;
ForwardedOrientationProof lastForwardedOrientation; // guarded by pendingMutex
std::uint64_t nextNativeBuildSerial{}; // guarded by pendingMutex; never reused
std::optional<PendingRotation> pending;
std::optional<PendingNativeBuild> pendingNative;
NativeBuildOwner nativeBuildOwner; // guarded by pendingMutex
std::atomic_bool available{};

// Only the real AuthInput stream is borrowed. Do not set LocalPlayer's pose,
// synthesize input ticks, change movement vectors, or send a second action.
// A previous forced sneak belongs to the exact client/player/world/dimension.
struct SneakOwner {
    ClientInstance* client{};
    LocalPlayer* player{};
    void const* world{};
    int dimension{};
    std::uint64_t session{};
    PacketSender* sender{};
    bool operator==(SneakOwner const&) const = default;
};
std::optional<SneakOwner> forcedSneakOwner; // guarded by pendingMutex

using SneakInput = PlayerAuthInputPacketPayload::InputData;

// One sender owns the borrowed packet and release obligation through origin().
// Nested genuine inputs pass through untouched. They cannot consume a stop,
// claim a vacated queue slot, or certify a prime across a physical release.
struct InputDelivery {
    static inline InputDelivery* active{}; // guarded by pendingMutex
    PlayerAuthInputPacket* packet{};
    bool acquired{},delivering{},duplicate{},interrupted{};
    explicit InputDelivery(PlayerAuthInputPacket& input) : packet(&input) {
        std::lock_guard lock(pendingMutex);
        if (!active) {
            active=this;
            acquired=true;
            return;
        }
        if (active->packet==packet && active->delivering) {
            duplicate=true;
            return;
        }
        auto const& flags=input.mInputData.get();
        if (flags.contains(SneakInput::StopSneaking) || flags.contains(SneakInput::SneakReleasedRaw)
            || flags.contains(SneakInput::PerformBlockActions)
            || flags.contains(SneakInput::PerformItemInteraction)
            || flags.contains(SneakInput::PerformItemStackRequest)
            || input.mItemUseTransaction.get() || input.mItemStackRequest.get()) {
            active->interrupted=true;
            if (pending && pending->requiresSneak) pending.reset();
        }
    }
    ~InputDelivery() {
        if (!acquired) return;
        std::lock_guard lock(pendingMutex);
        active=nullptr;
    }
    static bool busy() { return active && active->delivering; }
};

bool hasNativeAction(PlayerAuthInputPacket& input) {
    auto const& flags=input.mInputData.get();
    return input.mItemUseTransaction.get() || input.mItemStackRequest.get()
        || flags.contains(SneakInput::PerformItemInteraction)
        || flags.contains(SneakInput::PerformItemStackRequest)
        || flags.contains(SneakInput::PerformBlockActions);
}
struct ScopedPlacementSneak {
    decltype(std::declval<PlayerAuthInputPacket&>().mInputData.get()) flags;
    std::remove_reference_t<decltype(flags)> const saved;
    SneakOwner owner;
    bool priorForced{};
    bool forceActive{};
    bool addedStop{},addedSneak{},addedStart{};

    ScopedPlacementSneak(PlayerAuthInputPacket& packet,SneakOwner who)
        : flags(packet.mInputData.get()),saved(flags),owner(who) {
        std::lock_guard lock(pendingMutex);
        if (forcedSneakOwner && *forcedSneakOwner != owner) forcedSneakOwner.reset();
        priorForced=forcedSneakOwner.has_value();
        // On the very next genuine input (even cancellation or unrelated
        // input), restore server intent unless the user really is sneaking.
        if (priorForced && !saved.contains(SneakInput::Sneaking)
            && !saved.contains(SneakInput::StartSneaking)
            && !saved.contains(SneakInput::StopSneaking)) {
            flags.insert(SneakInput::StopSneaking);
            addedStop=true;
        }
    }
    void clear(SneakInput bit) {
        flags.mContainer.set(static_cast<unsigned>(bit),false);
    }
    ~ScopedPlacementSneak() {
        // Do not roll back unrelated native flags added by other sender hooks.
        if (addedStop) clear(SneakInput::StopSneaking);
        if (addedSneak) clear(SneakInput::Sneaking);
        if (addedStart) clear(SneakInput::StartSneaking);
    }
    ScopedPlacementSneak(ScopedPlacementSneak const&)=delete;
    [[nodiscard]] bool userReleasing() const {
        return saved.contains(SneakInput::StopSneaking)
            || saved.contains(SneakInput::SneakReleasedRaw);
    }
    [[nodiscard]] bool userSneaking() const {
        return saved.contains(SneakInput::Sneaking) || saved.contains(SneakInput::StartSneaking);
    }
    void force() {
        // Preserve transaction/rotation flags inserted since construction.
        // Only the synthetic Stop from our constructor may be removed. A real
        // user release is never overridden (caller drops the assisted action).
        if (addedStop) clear(SneakInput::StopSneaking);
        if (userSneaking()) return;
        flags.insert(SneakInput::Sneaking);
        addedSneak=true;
        if (!priorForced) {
            flags.insert(SneakInput::StartSneaking);
            addedStart=true;
        }
        forceActive=true;
    }
    template<class Forward> void forward(Forward&& send) {
        // A throw can occur after serialization. Retain forced ownership in
        // that case so the next real input still attempts to release it.
        if (forceActive) {
            std::lock_guard lock(pendingMutex);
            forcedSneakOwner=owner;
        }
        send();
        if (!forceActive && priorForced) {
            std::lock_guard lock(pendingMutex);
            if (forcedSneakOwner && *forcedSneakOwner==owner) forcedSneakOwner.reset();
        }
    }
};

struct ScopedExternalInputRotation {
    PlayerAuthInputPacket& input;
    Vec2 rot, interact, move, analog, raw;
    Vec3 camera;
    float head;
    ScopedExternalInputRotation(PlayerAuthInputPacket& p,float pitch,float yaw)
        : input(p),rot(p.mRot.get()),interact(p.mInteractRotation.get()),
          move(p.mMove.get()),analog(p.mAnalogMoveVector.get()),raw(p.mRawMoveVector.get()),
          camera(p.mCameraOrientation.get()),head(p.mYHeadRot) {
        auto remap=[&](Vec2 v) {
            auto r=preserveWorldMove(v.x,v.y,rot.y,yaw);return Vec2{r.x,r.y};
        };
        input.mMove.get()=remap(move);input.mAnalogMoveVector.get()=remap(analog);
        input.mRawMoveVector.get()=remap(raw);
        input.mRot.get()={pitch,yaw};input.mInteractRotation.get()={pitch,yaw};
        input.mYHeadRot=yaw;
        float const pRad=pitch*0.01745329251994329577F,yRad=yaw*0.01745329251994329577F;
        input.mCameraOrientation.get()={-std::sin(yRad)*std::cos(pRad),-std::sin(pRad),std::cos(yRad)*std::cos(pRad)};
    }
    ~ScopedExternalInputRotation() {
        input.mRot.get()=rot;input.mInteractRotation.get()=interact;input.mYHeadRot=head;
        input.mCameraOrientation.get()=camera;input.mMove.get()=move;
        input.mAnalogMoveVector.get()=analog;input.mRawMoveVector.get()=raw;
    }
    ScopedExternalInputRotation(ScopedExternalInputRotation const&)=delete;
};

std::int64_t bridgeCellKey(BlockPos const& p) noexcept {
    auto const x = static_cast<std::uint64_t>(static_cast<std::int64_t>(p.x)) & 0x3FFFFFFULL;
    auto const z = static_cast<std::uint64_t>(static_cast<std::int64_t>(p.z)) & 0x3FFFFFFULL;
    auto const y = static_cast<std::uint64_t>(static_cast<std::int64_t>(p.y)) & 0xFFFULL;
    return static_cast<std::int64_t>((x << 38U) | (z << 12U) | y);
}

template <class T>
BlockPos transactionSupport(T const& transaction) {
    if constexpr (requires { transaction.mPos.get(); }) {
        return transaction.mPos.get();
    } else {
        return transaction.mPos;
    }
}

template <class T>
auto transactionFace(T const& transaction) {
    if constexpr (requires { transaction.mFace; }) {
        return transaction.mFace;
    } else {
        return transaction.face;
    }
}

struct PraxisModuleLease {
    HMODULE module{};
    PraxisModuleLease() noexcept {
        if (!GetModuleHandleExW(0, L"PraxisCompanion.dll", &module))
            GetModuleHandleExW(0, L"praxiscompanion.dll", &module);
    }
    ~PraxisModuleLease() { if (module) FreeLibrary(module); }
    PraxisModuleLease(PraxisModuleLease const&) = delete;
    PraxisModuleLease& operator=(PraxisModuleLease const&) = delete;
};

using PraxisOwnerStatusV2Fn =
    lholo::flexible_placement_abi::FlexiblePlacementOwnerStatusV2(__cdecl*)(
        lholo::flexible_placement_abi::FlexiblePlacementOwnerQueryV2);

bool praxisOwnerStillLive(PendingRotation const& p) {
    PraxisModuleLease lease;
    if (!lease.module) return false;
    auto const status = reinterpret_cast<PraxisOwnerStatusV2Fn>(GetProcAddress(
        lease.module, "praxis_flexible_placement_v2_get_owner_status"));
    if (!status) return false;
    using namespace lholo::flexible_placement_abi;
    FlexiblePlacementOwnerQueryV2 query{};
    query.flags = p.flags;
    query.ownerToken = p.ownerToken;
    query.ownerEpoch = p.ownerEpoch;
    query.worldGeneration = p.worldGeneration;
    query.dimension = p.dimension;
    query.selectedSlot = p.slot;
    query.itemId = p.item.getId();
    query.itemAux = p.item.getIdAux();
    query.itemCount = p.item.mCount;
    auto const live = status(query);
    return live.version == kVersion2 && (live.flags & OwnerLive) != 0
        && live.ownerToken == p.ownerToken && live.ownerEpoch == p.ownerEpoch
        && live.worldGeneration == p.worldGeneration && live.dimension == p.dimension
        && live.selectedSlot == p.slot && live.itemId == p.item.getId()
        && live.itemAux == p.item.getIdAux()
        && live.itemCount == static_cast<std::uint32_t>(p.item.mCount);
}

// Strict stair uses MUST be attached to a genuine native AuthInput that
// already carries the same viewing direction. Never rewrite player/movement
// rotation or accept the local planner's yaw without this same-tick proof.
bool stillValid(PendingRotation const& p,ClientInstance& client) {
    auto& state=PlacementState::getInstance();
    if (GetTickCount64()>=p.expires || p.epoch!=state.manualInputEpoch()
        || client.getLocalPlayer()!=p.player || !client.isInGameInputEnabled()
        || structure::isGuiVisible()) return false;
    if (p.external) {
        // Praxis owns this one request only while its exact token/epoch is
        // still live. Mode transitions, focus loss, GUI entry, world reset,
        // and feature disable cancel it through the v2 contract; recheck the
        // LHolo side here as the final pre-serialization owner gate too.
        bool const easyMultiExternal = state.easyMultiPlacementActive();
        if (!p.ownerToken || !p.ownerEpoch || (state.enabled() && !easyMultiExternal)
            || state.manualMode() || state.rangeEnabled()
            || p.dimension != static_cast<int>(p.player->getDimensionId())) return false;
        if (!praxisOwnerStillLive(p)) return false;
    } else {
        // EasyMulti-owned rotation work must not survive RMB release or a
        // Flexible request admitted during the same physical press.
        if (state.easyMultiPlacementActive()) {
            bool const down = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
            state.observeEasyMultiPhysicalInput(down);
            if (!state.easyMultiInputActive(down)) return false;
        } else if (!state.enabled() && !state.manualMode() && !state.rangeEnabled()) return false;
    }
    auto const now=GetTickCount64();
    // A released first-click request must not be replayed; a held press can
    // continue without typematic timing, subject to the same-cell lock below.
    if (!p.external && state.manualMode() && !state.manualPlaceRequested()
        && !state.manualHeld()) return false;
    if (state.recentPlacementActive(p.cellKey,now)) return false;
    if (!p.external && !state.manualMode() && state.autoPlacementSuppressionsActive(now)
        && state.autoPlacementSuppressed(p.cellKey,now)) return false;
    if ((!p.external && fast::locked(p.slot)) || p.player->getSelectedItemSlot()!=p.slot) return false;
    auto const& item=p.player->getInventory().getItem(p.slot);
    if (state.manualMode() && state.manualPlacementItemAllowed(item.getTypeName())) return false;
    if (item.isNull() || item.getIdAux()!=p.item.getIdAux() || item.mCount!=p.item.mCount
        || !(item.mNetIdVariant.get() == p.item.mNetIdVariant.get())) return false;
    auto const& region=p.player->getDimensionBlockSource();
    if (!region.getBlock(p.cell).isAir()) return false;
    auto const* tx=std::get_if<ItemUseInventoryTransaction>(&p.payload->mVariantTransaction.get());
    if (!tx) return false;
    if (p.external) {
        auto const support = transactionSupport(*tx);
        auto const& destination = region.getBlock(p.cell);
        if (!destination.isAir()) return false;
        auto const local = tx->mClickPos.get();
        auto const eye = p.player->getEyePos();
        auto const worldHit = Vec3{static_cast<float>(support.x) + local.x,
            static_cast<float>(support.y) + local.y, static_cast<float>(support.z) + local.z};
        auto const dx = worldHit.x - eye.x, dy = worldHit.y - eye.y, dz = worldHit.z - eye.z;
        auto const pickRange = p.player->getPickRange();
        if (!std::isfinite(pickRange) || pickRange <= 0.0F || !std::isfinite(p.maxPickRange)
            || p.maxPickRange <= 0.0F || p.maxPickRange > pickRange + 0.001F
            || !std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz)
            || dx * dx + dy * dy + dz * dz > pickRange * pickRange) return false;
        if (p.airTarget) {
            if (support != p.cell || tx->mTargetBlockId != p.targetBlockId
                || region.getBlock(p.cell).mNetworkId != p.targetBlockId) return false;
        } else if (region.getBlock(p.support).isAir()
            || region.getBlock(p.support).mNetworkId != p.targetBlockId) return false;
        return support == p.support
            && transactionFace(*tx) == p.face
            && tx->mTargetBlockId == p.targetBlockId;
    }
    if (p.placementClient!=&client || p.placementSender!=&client.getPacketSender()
        || p.session!=state.placementSessionEpoch() || p.placementWorld!=&p.player->getLevel()
        || p.placementDimension!=static_cast<int>(p.player->getDimensionId())) return false;
    if (p.door) {
        BlockPos const above{p.cell.x,p.cell.y+1,p.cell.z};
        auto const upper=projection::queryPlacementProjection(*p.player,above);
        auto plan=*p.door;
        if (!upper.block || !upper.missing || upper.block->mNetworkId!=plan.upperId
            || plan.upperKey!=bridgeCellKey(above) || state.recentPlacementActive(plan.upperKey,now)
            || state.autoPlacementSuppressed(plan.upperKey,now)
            || !captureDoorNeighbors(region,p.cell,plan) || plan!=*p.door) return false;
    }
    auto const ghost=projection::queryPlacementProjection(*p.player,p.cell);
    auto const support=transactionSupport(*tx);
    {
        // Every deferred internal use can move during priming.
        auto const relative=tx->mClickPos.get();
        auto const eye=p.player->getEyePos();
        auto const dx=static_cast<float>(support.x)+relative.x-eye.x;
        auto const dy=static_cast<float>(support.y)+relative.y-eye.y;
        auto const dz=static_cast<float>(support.z)+relative.z-eye.z;
        auto const reach=p.player->getPickRange();
        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz)
            || !std::isfinite(reach) || reach<=0.0F
            || dx*dx+dy*dy+dz*dz>reach*reach) return false;
        if (p.requireVisibility && !queuedPlacementPathVisible(*p.player,p.cell,support,relative))
            return false;
    }
    Block const* placing=item.mBlock;
    if (!placing) placing=ghost.block;
    return ghost.block && ghost.missing && ghost.block->mNetworkId==p.ghostId
        && placing && placementSupportStillValid(region, support, transactionFace(*tx), p.cell, *placing)
        && (support==p.cell ? !p.requiresSneak
            : isInteractivePlacementSupport(region.getBlock(support))==p.requiresSneak)
        && region.getBlock(support).mNetworkId==tx->mTargetBlockId;
}

LL_TYPE_INSTANCE_HOOK(RotationAuthInputHook,ll::memory::HookPriority::Normal,
    LoopbackPacketSender,&LoopbackPacketSender::$sendToServer,void,Packet& packet) {
    app::hook_lifecycle::DetourGuard guard;
    if (!guard || !available.load(std::memory_order_acquire)) { origin(packet); return; }
    if (fastSend && equipmentPacket(packet.getId())) {
        auto const& equip=static_cast<MobEquipmentPacket const&>(packet);
        auto const& stack=equip.mItem.get();
        if (++fastSend->equips!=1 || (fastSend->equipment && fastSend->equipment!=&packet)
            || !fastSend->matchesEquipment(static_cast<std::uint64_t>(equip.mRuntimeId.get()),
                equip.mSlot,equip.mSelectedSlot,equip.mContainerId==ContainerID::Inventory,
                stack.getIdAux(),stack.mStackSize)) fastSend->conflict=true;
    }
    // Send-side evidence only: a Place transaction crossing this local sender
    // is not a server acknowledgement. Used by the native build attempt to
    // distinguish "GameMode returned but no use packet was emitted".
    if (packet.getId()==MinecraftPacketIds::InventoryTransaction) {
        auto& transactionPacket=static_cast<InventoryTransactionPacket&>(packet);
        if (native_inventory_swap::capturing && std::holds_alternative<NormalTransactionData>(transactionPacket.mVariantTransaction.get())) {
            ++native_inventory_swap::normalSends;
        }
        auto const* transaction=std::get_if<ItemUseInventoryTransaction>(
            &transactionPacket.mVariantTransaction.get());
        if (fastSend) {
            if (transaction && transaction->mActionType==ItemUseInventoryTransaction::ActionType::Place) {
                if (++fastSend->places!=1 || !activeNativeSendObservation()) fastSend->conflict=true;
            } else if (native_inventory_swap::capturing
                && std::holds_alternative<NormalTransactionData>(transactionPacket.mVariantTransaction.get())) {
                if (++fastSend->normals!=1) fastSend->conflict=true;
            } else fastSend->conflict=true;
        }
        if (transaction && transaction->mActionType != ItemUseInventoryTransaction::ActionType::Place) {
            if (auto* observation = activeNativeSendObservation()) observation->unrelatedUse = true;
        }
        if (transaction
            && transaction->mActionType
                == ItemUseInventoryTransaction::ActionType::Place) {
            if (native_inventory_swap::awaitingPlace) native_inventory_swap::placedSameTick = true;
            recordNativePlacePacket();
            if (auto* observation = activeNativeSendObservation(); observation && observation->expected) {
                auto const pos = transactionSupport(*transaction);
                auto const hit = transaction->mClickPos.get();
                auto const owner = ll::service::getClientInstance();
                bool const matched = owner && &owner->getPacketSender()==static_cast<PacketSender*>(this)
                    && (!fastSend || fastItemMatches(*transaction,*observation->expected))
                    && observation->matches(pos.x,pos.y,pos.z,transactionFace(*transaction),
                    transaction->mSlot,transaction->mTargetBlockId,hit.x,hit.y,hit.z);
                origin(packet);
                if (matched) ++observation->matchingReturns;
                else if (fastSend) fastSend->conflict=true;
                return;
            }
        }
    }

    {
        std::lock_guard lock(pendingMutex);
        if (pending && pending->external) {
            static std::uint64_t tracedExpires{};
            static unsigned observed{};
            if (tracedExpires != pending->expires) { tracedExpires=pending->expires; observed=0; }
            if (observed++ < 4)
                traceFlexibleDelivery("packet id=%u external=1 threadMatch=%d expiresIn=%lld", unsigned(packet.getId()),
                    pending->thread==std::this_thread::get_id(),
                    static_cast<long long>(pending->expires)-static_cast<long long>(GetTickCount64()));
        }
    }
    if (packet.getId()!=MinecraftPacketIds::PlayerAuthInputPacket) { origin(packet);return; }
    auto client=ll::service::getClientInstance();
    if (!client || &client->getPacketSender()!=static_cast<PacketSender*>(this)) {
        { std::lock_guard lock(pendingMutex); lastForwardedOrientation.clear(); }
        origin(packet);return;
    }
    // Queue ownership and recent-cell locking govern pending actions; no
    // wall-clock pacing may defer a distinct eligible target.
    auto& input=static_cast<PlayerAuthInputPacket&>(packet);
    using Input=PlayerAuthInputPacketPayload::InputData;
    auto const worldIdentity = [&]() -> void const* {
        auto* player=client->getLocalPlayer();
        return player ? static_cast<void const*>(&player->getLevel()) : nullptr;
    };
    InputDelivery delivery(input);
    if (!delivery.acquired) {
        if (!delivery.duplicate) origin(packet);
        return;
    }
    auto* const sneakPlayer=client->getLocalPlayer();
    if (!sneakPlayer) {
        { std::lock_guard lock(pendingMutex); forcedSneakOwner.reset();
          pending.reset(); lastForwardedOrientation.clear(); }
        origin(packet); return;
    }
    ScopedPlacementSneak sneak(input,{client,sneakPlayer,worldIdentity(),
        static_cast<int>(sneakPlayer->getDimensionId()),PlacementState::getInstance().placementSessionEpoch(),
        &client->getPacketSender()});
    auto const forwardPacket=[&] { sneak.forward([&] { origin(packet); }); };

    // Observe only after origin returned normally. This is last forwarded
    // client input, never a server acknowledgement or a guessed camera yaw.
    auto const forwardOrientation = [&](std::uint64_t generation, bool fromExternal=false,
        std::uint64_t token=0, std::uint64_t owner=0) {
        auto* const playerBefore=client->getLocalPlayer();
        auto const* const worldBefore=worldIdentity();
        auto const epochBefore=PlacementState::getInstance().manualInputEpoch();
        auto const tickBefore=static_cast<std::uint64_t>(input.mClientTick.get().mValue);
        auto const pitchBefore=input.mRot.get().x, yawBefore=input.mRot.get().y;
        auto const coherentBefore=coherentForwardedLook(pitchBefore,yawBefore,
            input.mInteractRotation.get().x,input.mInteractRotation.get().y,
            input.mYHeadRot,input.mCameraOrientation.get().x,
            input.mCameraOrientation.get().y,input.mCameraOrientation.get().z);
        auto const forwarded=app::invokeNativeCallback([&] { forwardPacket(); },
            [](char const* reason) noexcept { app::reportNativeCallbackFailure("rotation input forward",reason); });
        // Never attribute an old packet to a newly entered world/player or to
        // a native action installed by the original sender during forwarding.
        bool const unowned=!hasNativeAction(input);
        bool const coherentAfter=coherentForwardedLook(pitchBefore,yawBefore,
            input.mInteractRotation.get().x,input.mInteractRotation.get().y,
            input.mYHeadRot,input.mCameraOrientation.get().x,
            input.mCameraOrientation.get().y,input.mCameraOrientation.get().z);
        bool const unchanged=playerBefore==client->getLocalPlayer()
            && worldBefore==worldIdentity()
            && epochBefore==PlacementState::getInstance().manualInputEpoch()
            && tickBefore==static_cast<std::uint64_t>(input.mClientTick.get().mValue)
            && pitchBefore==input.mRot.get().x && yawBefore==input.mRot.get().y;
        std::lock_guard lock(pendingMutex);
        if (forwarded && unowned && unchanged && coherentBefore && coherentAfter)
            lastForwardedOrientation.observe(playerBefore,client,
            worldBefore,std::this_thread::get_id(),epochBefore,generation,
            tickBefore,pitchBefore,yawBefore,fromExternal,token,owner);
        else lastForwardedOrientation.clear();
        return forwarded && unowned && unchanged && coherentBefore && coherentAfter;
    };
    // Honor physical release even on a different sending thread or a
    // packet that must remain wholly owned by a native action.
    if (sneak.userReleasing()) {
        std::lock_guard lock(pendingMutex);
        if (pending && pending->requiresSneak) pending.reset();
    }
    // Never overwrite native interaction/stack request/block-action ownership.
    if (hasNativeAction(input)) {
        { std::lock_guard lock(pendingMutex); lastForwardedOrientation.clear();
          if (pending) {
              if (pending->requireNativeRotationSync) pending->warmup.reset();
              pending->sneakPrimeTick.reset();
          } }
        forwardPacket();return;
    }
    // QA native-only directional route. The genuine AuthInput is forwarded with
    // the planned rotation first; the native buildBlock is then scheduled after
    // the origin returned. The number of genuine inputs is selected explicitly
    // by the QA route, never treated as a server acknowledgement.
    std::optional<PendingNativeBuild> nativeRequest;
    {
        std::lock_guard lock(pendingMutex);
        if (pendingNative) {
            auto const now=GetTickCount64();
            auto const epoch=PlacementState::getInstance().manualInputEpoch();
            if (pendingNative->expires<=now || pendingNative->epoch!=epoch
                || pendingNative->thread!=std::this_thread::get_id()
                || pendingNative->player!=client->getLocalPlayer()) {
                pendingNative.reset();
            } else {
                nativeRequest=*pendingNative;
            }
        }
    }
    if (nativeRequest) {
        auto& state=PlacementState::getInstance();
        bool const down=(GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        state.observeEasyMultiPhysicalInput(down);
        bool const easyMultiReleased = nativeRequest->request.mode
                == static_cast<std::uint8_t>(PlacementMode::EasyMulti)
            && !state.easyMultiInputActive(down);
        if (easyMultiReleased
            || (!state.enabled() && !state.manualMode() && !state.rangeEnabled())) {
            { std::lock_guard lock(pendingMutex); pendingNative.reset(); }
            forwardPacket();return;
        }
        if (!client->isInGameInputEnabled() || structure::isGuiVisible()) {
            { std::lock_guard lock(pendingMutex); pendingNative.reset(); }
            forwardPacket();return;
        }
        // A previously forwarded, non-owning genuine input with this exact
        // facing already satisfies the earlier-input half of a prime route.
        // Never use the current input as its own proof or skip its forwarding.
        bool previouslyForwarded=false;
        if (nativeRequest->request.rotationRequired) {
            std::lock_guard lock(pendingMutex);
            previouslyForwarded=lastForwardedOrientation.matches(
                nativeRequest->player,client,worldIdentity(),std::this_thread::get_id(),
                nativeRequest->epoch,nativeRequest->epoch,
                static_cast<std::uint64_t>(input.mClientTick.get().mValue),
                nativeRequest->request.pitch,nativeRequest->request.yaw);
        }
        std::optional<ScopedExternalInputRotation> nativeRotation;
        if (nativeRequest->request.rotationRequired) {
            nativeRotation.emplace(input,nativeRequest->request.pitch,
                nativeRequest->request.yaw);
        }
        auto const* const nativeWorldBefore=worldIdentity();
        auto const nativeTickBefore=static_cast<std::uint64_t>(input.mClientTick.get().mValue);
        auto const forwarded=app::invokeNativeCallback([&] { forwardPacket(); },
            [](char const* reason) noexcept {
                app::reportNativeCallbackFailure("native build rotation input",reason);
            });
        // The origin can reenter a native owner or replace the world/input.
        // Never schedule the copied old request against a different owner.
        bool const stillOwner=forwarded && client->getLocalPlayer()==nativeRequest->player
            && worldIdentity()==nativeWorldBefore
            && state.manualInputEpoch()==nativeRequest->epoch
            && static_cast<std::uint64_t>(input.mClientTick.get().mValue)==nativeTickBefore
            && (!nativeRequest->request.rotationRequired
                || (input.mRot.get().x==nativeRequest->request.pitch
                    && std::remainder(input.mRot.get().y-nativeRequest->request.yaw,360.F)==0.0F
                    && coherentForwardedLook(input.mRot.get().x,input.mRot.get().y,
                        input.mInteractRotation.get().x,input.mInteractRotation.get().y,
                        input.mYHeadRot,input.mCameraOrientation.get().x,
                        input.mCameraOrientation.get().y,input.mCameraOrientation.get().z)))
            && !input.mItemUseTransaction.get() && !input.mItemStackRequest.get()
            && !input.mInputData.get().contains(Input::PerformItemInteraction)
            && !input.mInputData.get().contains(Input::PerformItemStackRequest)
            && !input.mInputData.get().contains(Input::PerformBlockActions);
        { std::lock_guard lock(pendingMutex); lastForwardedOrientation.clear();
          if (!stillOwner && pendingNative && pendingNative->player==nativeRequest->player
              && pendingNative->epoch==nativeRequest->epoch
              && sameNativeBuildOwner(nativeRequest->serial,pendingNative->serial))
              pendingNative.reset(); }
        if (!stillOwner) return;
        bool schedule=false;
        {
            std::lock_guard lock(pendingMutex);
            if (!pendingNative || pendingNative->player!=nativeRequest->player
                || pendingNative->epoch!=nativeRequest->epoch
                || !sameNativeBuildOwner(nativeRequest->serial,pendingNative->serial))
                schedule=false;
            else {
                auto& pendingBuild=*pendingNative;
                schedule=nativeRotationReadyAfterForward(pendingBuild.request.route,
                    pendingBuild.rotationPrimes,pendingBuild.waitNextAuth,previouslyForwarded);
                if (schedule) {
                    // Transfer queue ownership atomically with admission.
                    schedule=nativeBuildOwner.schedule(nativeRequest->serial,GetTickCount64());
                    if (schedule) pendingNative.reset();
                }
            }
        }
        if (schedule) {
            auto const request=nativeRequest->request;
            traceFlexibleDelivery("QA_NATIVE_BUILD route=%s cell=%d,%d,%d yaw=%.2f pitch=%.2f",
                nativeRotationRouteName(request.route),
                request.cellX,request.cellY,request.cellZ,request.yaw,request.pitch);
            auto const token=nativeRequest->serial;
            try {
                ll::thread::ClientThreadExecutor::getDefault().execute([request,token] {
                    {
                        std::lock_guard lock(pendingMutex);
                        // A canceled or expired delayed task cannot execute.
                        if (!nativeBuildOwner.begin(token,GetTickCount64())) return;
                    }
                    struct ReleaseOwner {
                        std::uint64_t token;
                        ~ReleaseOwner() noexcept {
                            std::lock_guard lock(pendingMutex);
                            nativeBuildOwner.complete(token);
                        }
                    } release{token};
                    try {
                        auto client=ll::service::getClientInstance();
                        if (client && client->getLocalPlayer())
                            (void)executeNativeBuildRequest(*client->getLocalPlayer(),request);
                    } catch (...) {
                        traceFlexibleDelivery("QA_NATIVE_BUILD_EXECUTION_FAILED cell=%d,%d,%d",
                            request.cellX,request.cellY,request.cellZ);
                    }
                });
            } catch (...) {
                { std::lock_guard lock(pendingMutex); nativeBuildOwner.complete(token); }
                // Scheduler failure is a native failure, not a legacy fallback.
                traceFlexibleDelivery("QA_NATIVE_BUILD_SCHEDULE_FAILED cell=%d,%d,%d",
                    request.cellX,request.cellY,request.cellZ);
            }
        }
        return;
    }

    std::optional<PendingRotation> request;
    {
        std::lock_guard lock(pendingMutex);
        if (pending && pending->thread==std::this_thread::get_id()) {
            delivery.delivering=true;
            request=std::move(pending);pending.reset();
        }
    }
    if (!request) {
        (void)forwardOrientation(PlacementState::getInstance().manualInputEpoch());
        return;
    }
    // Direction-sensitive placements cannot steal a native item/block action.
    // The guard above checks packet ownership; when a different facing is
    // required, native input ticks first synchronize server rotation. A
    // scoped packet override preserves world movement and restores all fields
    // after forwarding without changing the player's rendered local camera.
    bool valid=false;
    app::invokeNativeCallback([&] { valid=stillValid(*request,*client); },
        [](char const* reason) noexcept { app::reportNativeCallbackFailure("rotation placement validation",reason); });
    if (request->external)
        traceFlexibleDelivery("validate=%d face=%u requestedYaw=%.2f nativeYaw=%.2f cell=%d,%d,%d",
            valid,unsigned(request->face),request->yaw,input.mRot.get().y,
            request->cell.x,request->cell.y,request->cell.z);
    if (!valid) {
        // Capture a bounded diagnostic for live failures. A queued placement
        // can be canceled by an inventory change, world update, UI transition
        // or epoch change before the native input arrives; no placement is sent.
        if (!request->external)
            traceFlexibleDelivery("LHOLO_ROTATION_DROP cell=%d,%d,%d slot=%d selected=%d epoch=%llu currentEpoch=%llu expiresIn=%lld",
                request->cell.x,request->cell.y,request->cell.z,request->slot,
                client->getLocalPlayer()
                    ? client->getLocalPlayer()->getSelectedItemSlot() : -1,
                static_cast<unsigned long long>(request->epoch),
                static_cast<unsigned long long>(PlacementState::getInstance().manualInputEpoch()),
                static_cast<long long>(request->expires)-static_cast<long long>(GetTickCount64()));
        (void)forwardOrientation(PlacementState::getInstance().manualInputEpoch());return;
    }
    // Establish sneak on an earlier real input before an interactive use.
    // This is send-side evidence only, never proof that BDS applied the pose.
    auto const sneakTick=static_cast<std::uint64_t>(input.mClientTick.get().mValue);
    auto const validSneakPrime=[&] {
        auto const& flags=input.mInputData.get();
        return client->getLocalPlayer()==request->player && worldIdentity()==sneak.owner.world
            && &client->getPacketSender()==sneak.owner.sender
            && request->placementDimension==static_cast<int>(request->player->getDimensionId())
            && request->session==PlacementState::getInstance().placementSessionEpoch()
            && static_cast<std::uint64_t>(input.mClientTick.get().mValue)==sneakTick
            && (flags.contains(Input::Sneaking) || (sneak.userSneaking() && flags.contains(Input::StartSneaking)))
            && (!sneak.addedStart || flags.contains(Input::StartSneaking))
            && !flags.contains(Input::StopSneaking) && !flags.contains(Input::SneakReleasedRaw)
            && !hasNativeAction(input);
    };
    if (request->requiresSneak) {
        if (sneak.userReleasing()) {
            (void)forwardOrientation(PlacementState::getInstance().manualInputEpoch());
            return;
        }
        if (!request->sneakPrimeTick || sneakTick<=*request->sneakPrimeTick
            || (!sneak.priorForced && !sneak.userSneaking())) {
            sneak.force();
            auto const forwarded=app::invokeNativeCallback([&] { forwardPacket(); },
                [](char const* reason) noexcept { app::reportNativeCallbackFailure("placement sneak prime",reason); });
            { std::lock_guard lock(pendingMutex); lastForwardedOrientation.clear(); }
            if (forwarded && validSneakPrime()) {
                if (!request->sneakPrimeTick || sneakTick>*request->sneakPrimeTick)
                    request->sneakPrimeTick=sneakTick;
                std::lock_guard lock(pendingMutex);
                if (!pending && !delivery.interrupted && available.load(std::memory_order_acquire)
                    && GetTickCount64()<request->expires
                    && request->epoch==PlacementState::getInstance().manualInputEpoch())
                    pending=std::move(request);
            }
            return;
        }
    }
    // Existing fallback primes two distinct genuine inputs before a later
    // placement. A previous actually forwarded same-session/world/epoch input
    // with matching facing can instead supply send-side orientation evidence;
    // neither local camera alignment nor forwarding implies server acceptance.
    // Keep the fallback for any unproven facing-sensitive placement.
    bool const needsWarmup=request->strictStair || request->requireNativeRotationSync
        || needsOrientationWarmup(request->external,
            request->requireNativeRotationSync,input.mRot.get().x,input.mRot.get().y,
            request->pitch,request->yaw);
    std::optional<ScopedExternalInputRotation> externalRotation;
    if (request->requireNativeRotationSync) {
        auto const tick=static_cast<std::uint64_t>(input.mClientTick.get().mValue);
        bool proven=false;
        {
            std::lock_guard lock(pendingMutex);
            proven=lastForwardedOrientation.matches(request->player,client,worldIdentity(),
                std::this_thread::get_id(),request->epoch,
                request->external ? request->worldGeneration : request->epoch,
                tick,request->pitch,request->yaw,request->external,
                request->external ? request->ownerToken : 0,
                request->external ? request->ownerEpoch : 0);
        }
        // One earlier genuinely forwarded, non-owning AuthInput with exactly
        // this facing is sufficient send-side evidence. A queue, local camera,
        // same tick, or another world/owner cannot shorten the old pre-roll.
        bool const placeNow=!needsWarmup || proven || request->warmup.ready(tick);
        externalRotation.emplace(input,request->pitch,request->yaw);
        if (!placeNow) {
            if (request->requiresSneak) sneak.force();
            auto const forwarded=forwardOrientation(
                request->external ? request->worldGeneration : request->epoch,request->external,
                request->external ? request->ownerToken : 0,
                request->external ? request->ownerEpoch : 0);
            if (forwarded && (!request->requiresSneak || validSneakPrime())) {
                request->warmup.forwardedPrime(tick);
                traceFlexibleDelivery("BDS_PRIME tick=%llu primes=%u yaw=%.2f head=%.2f no-placement=1",
                    static_cast<unsigned long long>(tick),request->warmup.primes,request->yaw,float(input.mYHeadRot));
                std::lock_guard lock(pendingMutex);
                if (!pending && !delivery.interrupted && available.load(std::memory_order_acquire)
                    && GetTickCount64()<request->expires
                    && request->epoch==PlacementState::getInstance().manualInputEpoch()) pending=std::move(request);
            }
            return;
        }
        traceFlexibleDelivery("BDS_PLACE tick=%llu primes=%u yaw=%.2f head=%.2f",
            static_cast<unsigned long long>(tick),request->warmup.primes,request->yaw,float(input.mYHeadRot));
    }
    auto const savedRotation=input.mInteractRotation.get();
    auto const savedPlayerRotation=input.mRot.get();
    auto const savedFlags=input.mInputData.get();
    bool attached=false;
    app::invokeNativeCallback([&] {
        auto& payload=*request->payload;
        auto* tx=std::get_if<ItemUseInventoryTransaction>(&payload.mVariantTransaction.get());
        if (!tx) return;
        // LHolo's projected placements have an exact, native-predicted target
        // state. Singleplayer's integrated server may still read ServerPlayer
        // facing rather than the packet fields, so borrow the verified facing
        // for this exact transaction (never a raw block-state rewrite).
        if (request->external && request->requireNativeRotationSync)
            traceFlexibleDelivery("BDS_PROTOCOL_ONLY local-receiver-override=0 primes=%u",request->warmup.primes);
        if (!request->external) {
            auto const& pos=input.mPos.get();
            if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return;
            auto const& from=tx->mFromPos.get();
            if (request->explicitRotation && (request->requireVisibility || from.x!=pos.x || from.y!=pos.y || from.z!=pos.z)) {
                auto const ghost=projection::queryPlacementProjection(*request->player,request->cell);
                if (!ghost.block || !ghost.missing || ghost.block->mNetworkId!=request->ghostId
                    || !queuedPredictionMatches(*request->player,request->cell,*ghost.block,request->item,
                        transactionFace(*tx),tx->mClickPos.get(),request->pitch,request->yaw)) return;
            }
            tx->mFromPos=pos;
        }
        // Preserve native legacy request ID / slot actions / transaction fields.
        auto transaction=std::make_unique<PackedItemUseLegacyInventoryTransaction>(
            PackedItemUseLegacyInventoryTransaction{payload.mLegacyRequestId.get(),
                payload.mLegacySetItemSlots.get(),*tx});
        auto& state=PlacementState::getInstance();
        if (request->requiresSneak) {
            std::lock_guard lock(pendingMutex);
            if (delivery.interrupted || request->epoch!=state.manualInputEpoch()
                || !available.load(std::memory_order_acquire)) return;
        }
        if (!request->external && !state.easyMultiMode()
            && !state.claimOrdinaryPlacementTick(static_cast<std::uint64_t>(
                request->player->getLevel().getCurrentTick().tickID))) {
            telemetry::count(telemetry::Event::PlacementTickBudget);
            return;
        }
        if (!request->external && request->requireNativeRotationSync) {
            rememberLocalPlacementRotation(*request->player,request->cell,*tx,
                request->pitch,request->yaw,0x4C486F6C6F455059ULL,
                request->epoch+1U,request->ghostId);
        }
        input.mItemUseTransaction=std::move(transaction);
        attached=true;
        // The two network rotations must agree when the server evaluates
        // stairs. All other gameplay/local facing stays unchanged.
        if (request->requireNativeRotationSync)
            input.mRot.get()={request->pitch,request->yaw};
        if (request->explicitRotation)
            input.mInteractRotation.get()={request->pitch,request->yaw};
        input.mInputData.get().insert(Input::PerformItemInteraction);
    },[](char const* reason) noexcept { app::reportNativeCallbackFailure("rotation placement attach",reason); });
    // Forward one fresh native input: its tick, movement, camera and main/head
    // rotations are unchanged. No invented movement packet or duplicate tick.
    if (request->external)
        traceFlexibleDelivery("forward attached=%d packetYaw=%.2f interactYaw=%.2f localYaw=%.2f",
            attached,input.mRot.get().y,input.mInteractRotation.get().y,request->player->getRotation().y);
    if (attached && request->requiresSneak) sneak.force();
    auto const forwarded=app::invokeNativeCallback([&] { forwardPacket(); },
        [](char const* reason) noexcept { app::reportNativeCallbackFailure("rotation placement forward",reason); });
    { std::lock_guard lock(pendingMutex); lastForwardedOrientation.clear(); }
    if (attached) input.mItemUseTransaction.reset();
    input.mInteractRotation.get()=savedRotation;
    input.mRot.get()=savedPlayerRotation;
    input.mInputData.get()=savedFlags;
    if (attached) {
        if (forwarded)
            telemetry::swapPhases().mark(request->inventorySwapSerial, telemetry::SwapPhase::Send, GetTickCount64());
        else
            telemetry::swapPhases().mark(request->inventorySwapSerial, telemetry::SwapPhase::Rejected, GetTickCount64());
        // A native forwarding exception may occur after serialization. Bound
        // that ambiguous attempt too; never immediately replay an uncertain use.
        auto& state=PlacementState::getInstance();auto const now=GetTickCount64();
        state.recordRecentPlacement(request->cellKey,now,now+500);
        if (request->door) state.recordRecentPlacement(request->door->upperKey,now,now+500);
        if (forwarded && state.manualMode() && state.manualInputEpoch()==request->epoch) {
            state.setLastManualPlaceAt(now);state.setManualPlaceRequested(false);
        }
        // Forwarded is not server acceptance; existing 500ms retry remains.
    }
}
}

extern "C" __declspec(dllexport)
std::uint32_t lholo_flexible_placement_v1_get_status() noexcept {
    auto& state = lholo::place::detail::PlacementState::getInstance();
    std::uint32_t result{};
    bool const down = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    state.observeEasyMultiPhysicalInput(down);
    // EasyMulti never claims the external ABI owner bit: RMB-up is inactive,
    // and RMB-down must remain available to vanilla or Praxis Flexible.
    if (state.enabled() && !state.easyMultiPlacementActive())
        result |= lholo::flexible_placement_abi::EasyPlaceOwnsPlacement;
    if (state.manualMode()) result |= lholo::flexible_placement_abi::ManualOwnsPlacement;
    if (state.rangeEnabled()) result |= lholo::flexible_placement_abi::RangeOwnsPlacement;
    return result;
}

extern "C" __declspec(dllexport)
std::uint32_t lholo_flexible_placement_v1_queue(
    lholo::flexible_placement_abi::FlexiblePlacementRequest request) noexcept {
    // v1 has no owner token, focus epoch, world generation, or dispatch
    // cancellation. Keep the symbol for old binaries, but fail closed.
    if (request.version != lholo::flexible_placement_abi::kVersion || request.reserved != 0)
        return lholo::flexible_placement_abi::QueueRejected;
    return lholo::flexible_placement_abi::QueueUnavailable;
}

extern "C" __declspec(dllexport)
lholo::flexible_placement_abi::FlexiblePlacementStatusV2
lholo_flexible_placement_v2_get_status() noexcept {
    using namespace lholo::flexible_placement_abi;
    FlexiblePlacementStatusV2 result{};
    try {
        if (!available.load(std::memory_order_acquire)) return result;
        auto& state = PlacementState::getInstance();
        bool const down = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        state.observeEasyMultiPhysicalInput(down);
        if (state.manualMode()) result.statusBits |= ManualOwnsPlacement;
        if (state.rangeEnabled()) result.statusBits |= RangeOwnsPlacement;
        std::lock_guard lock(pendingMutex);
        if (pending && pending->external
            && (GetTickCount64() >= pending->expires || pending->epoch != state.manualInputEpoch())) {
            traceFlexibleDelivery("retire-expired pending request (was falsely reported busy)");
            pending.reset();
        }
        // EasyMulti reports no competing EasyPlace owner in either input
        // state. The external token below still preserves a quick-tap request.
        if (state.enabled() && !state.easyMultiPlacementActive())
            result.statusBits |= EasyPlaceOwnsPlacement;
        if (pending && pending->external) {
            result.ownerToken = pending->ownerToken;
            result.ownerEpoch = pending->ownerEpoch;
            result.worldGeneration = pending->worldGeneration;
            result.dimension = pending->dimension;
        }
    } catch (...) {
        result = {};
    }
    return result;
}

extern "C" __declspec(dllexport)
std::uint32_t lholo_flexible_placement_v2_queue(
    lholo::flexible_placement_abi::FlexiblePlacementRequestV2 request) noexcept {
    using namespace lholo::flexible_placement_abi;
    constexpr auto knownFlags = RequestGameplay | RequestFocused | RequestGuiClear
        | RequestModifiers | RequestAirTarget | RequestRotationSync
        | RequestRotationMode | RequestOffsetMode | RequestAdjacentMode;
    constexpr auto modeFlags = RequestRotationMode | RequestOffsetMode | RequestAdjacentMode;
    try {
        if (request.version != kVersion2 || request.reserved != 0 || request.reserved2 != 0
            || (request.flags & ~knownFlags) != 0
            || (request.flags & (RequestGameplay | RequestFocused | RequestGuiClear | RequestModifiers))
                != (RequestGameplay | RequestFocused | RequestGuiClear | RequestModifiers)
            || (request.flags & modeFlags) == 0
            || request.ownerToken == 0 || request.ownerEpoch == 0 || request.face >= 6
            || request.selectedSlot < 0 || request.selectedSlot >= 9
            || !std::isfinite(request.relativeHitX) || !std::isfinite(request.relativeHitY)
            || !std::isfinite(request.relativeHitZ) || !std::isfinite(request.pitch)
            || !std::isfinite(request.yaw) || !std::isfinite(request.maxPickRange)
            || std::fabs(request.pitch) > 90.F || request.maxPickRange <= 0.0F) return QueueRejected;
        if (lholo_flexible_placement_v1_get_status() != 0) return QueueBusy;
        auto client = ll::service::getClientInstance();
        if (!client || !client->isInGameInputEnabled() || structure::isGuiVisible()) return QueueRejected;
        auto* player = client->getLocalPlayer();
        if (!player || static_cast<int>(player->getDimensionId()) != request.dimension) return QueueRejected;
        auto const pickRange = player->getPickRange();
        if (!std::isfinite(pickRange) || pickRange <= 0.0F || request.maxPickRange > pickRange + 0.001F)
            return QueueRejected;
        auto const& item = player->getInventory().getItem(request.selectedSlot);
        if (item.isNull() || item.mCount == 0 || !item.mBlock || item.getId() != request.itemId
            || item.getIdAux() != request.itemAux
            || static_cast<std::uint32_t>(item.mCount) != request.itemCount) return QueueRejected;
        auto const inRange = [](float value) { return value >= 0.0F && value <= 1.0F; };
        auto const on = [](float value, float boundary) { return std::fabs(value - boundary) <= 0.0001F; };
        auto const local = Vec3{request.relativeHitX, request.relativeHitY, request.relativeHitZ};
        if (!inRange(local.x) || !inRange(local.y) || !inRange(local.z)) return QueueRejected;
        if ((request.face == 0 && !on(local.y, 0.0F)) || (request.face == 1 && !on(local.y, 1.0F))
            || (request.face == 2 && !on(local.z, 0.0F)) || (request.face == 3 && !on(local.z, 1.0F))
            || (request.face == 4 && !on(local.x, 0.0F)) || (request.face == 5 && !on(local.x, 1.0F)))
            return QueueRejected;
        auto const inWorld = [](std::int64_t x, std::int64_t y, std::int64_t z) {
            return x >= -30000000LL && x <= 30000000LL && z >= -30000000LL && z <= 30000000LL
                && y >= -2048LL && y <= 4096LL;
        };
        auto const sx = static_cast<std::int64_t>(request.supportX);
        auto const sy = static_cast<std::int64_t>(request.supportY);
        auto const sz = static_cast<std::int64_t>(request.supportZ);
        bool const airTarget = (request.flags & RequestAirTarget) != 0;
        auto const dx = airTarget ? sx : sx + (request.face == 5 ? 1 : request.face == 4 ? -1 : 0);
        auto const dy = airTarget ? sy : sy + (request.face == 1 ? 1 : request.face == 0 ? -1 : 0);
        auto const dz = airTarget ? sz : sz + (request.face == 3 ? 1 : request.face == 2 ? -1 : 0);
        if (!inWorld(sx, sy, sz) || !inWorld(dx, dy, dz)) return QueueRejected;
        BlockPos const support{request.supportX, request.supportY, request.supportZ};
        BlockPos const destination{static_cast<int>(dx), static_cast<int>(dy), static_cast<int>(dz)};
        auto& region = player->getDimensionBlockSource();
        if (!region.getBlock(destination).isAir()) return QueueRejected;
        if (airTarget) {
            if (support != destination
                || region.getBlock(destination).mNetworkId != request.targetBlockId
                || !item.mBlock->getBlockType().mIsOpaqueFullBlock
                || item.mBlock->getBlockType().isSlabBlock()) return QueueRejected;
        } else if (region.getBlock(support).isAir()
            || region.getBlock(support).mNetworkId != request.targetBlockId) return QueueRejected;
        auto const eye = player->getEyePos();
        Vec3 const worldHit{static_cast<float>(request.supportX) + local.x,
            static_cast<float>(request.supportY) + local.y, static_cast<float>(request.supportZ) + local.z};
        auto const vx = worldHit.x - eye.x, vy = worldHit.y - eye.y, vz = worldHit.z - eye.z;
        if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz)
            || vx * vx + vy * vy + vz * vz > pickRange * pickRange) return QueueRejected;
        auto transactionBase = ComplexInventoryTransaction::fromType(
            ComplexInventoryTransaction::Type::ItemUseTransaction, InventoryTransaction{}
        );
        if (!transactionBase) return QueueRejected;
        auto& transaction = static_cast<ItemUseInventoryTransaction&>(*transactionBase);
        transaction.mType = ComplexInventoryTransaction::Type::ItemUseTransaction;
        transaction.mActionType = ItemUseInventoryTransaction::ActionType::Place;
        transaction.mTriggerType = ItemUseInventoryTransaction::TriggerType::PlayerInput;
        transaction.mPos = support;
        transaction.mFace = static_cast<uchar>(request.face);
        transaction.mSlot = request.selectedSlot;
        transaction.mHand = HandSlot::Mainhand;
        transaction.mFromPos = player->getPosition();
        transaction.mClickPos = local;
        transaction.mClientPredictedResult = ItemUseInventoryTransaction::PredictedResult::Success;
        transaction.mClientCooldownState = ItemUseInventoryTransaction::ClientCooldownState::Off;
        transaction.mTargetBlockId = request.targetBlockId;
        transaction.setSelectedItem(item);
        transaction.mItem.get().mIncludeNetIds = true;
        return lholo::place::detail::queueExternalRotationPlacement(
            *player,destination,support,request.targetBlockId,static_cast<uchar>(request.face),
            request.selectedSlot,item,request.pitch,request.yaw,std::move(transactionBase),
            request.ownerToken,request.ownerEpoch,request.worldGeneration,request.dimension,
            request.flags,request.maxPickRange)
            ? QueueAccepted : QueueRejected;
    } catch (...) { return QueueRejected; }
}

extern "C" __declspec(dllexport)
std::uint32_t lholo_flexible_placement_v2_cancel(
    std::uint64_t ownerToken, std::uint64_t ownerEpoch) noexcept {
    try {
        if (!available.load(std::memory_order_acquire)) return lholo::flexible_placement_abi::QueueUnavailable;
        return lholo::place::detail::cancelExternalRotationPlacement(ownerToken, ownerEpoch)
            ? lholo::flexible_placement_abi::QueueAccepted
            : lholo::flexible_placement_abi::QueueRejected;
    } catch (...) {
        return lholo::flexible_placement_abi::QueueRejected;
    }
}

bool queueRotationPlacement(LocalPlayer& player,BlockPos const& cell,std::int64_t cellKey,
    unsigned ghostId,int slot,ItemStack const& item,float pitch,float yaw,
    std::unique_ptr<ComplexInventoryTransaction> tx,
    bool requireNativeRotationSync,bool requireStairWarmup,std::uint64_t inventorySwapSerial,bool requiresSneak,bool explicitRotation,DoorPlacementPlan const* door) {
    // Both angles must be validated before borrowing any native packet state.
    // Pitch is the Bedrock interaction pitch in [-90,90]; do not set camera,
    // body/head yaw or invent a second network tick.
    if (!available.load(std::memory_order_acquire) || !tx
        || !std::isfinite(pitch) || !std::isfinite(yaw)
        || std::fabs(pitch)>90.F || slot<0 || slot>=9) return false;
    auto client=ll::service::getClientInstance();
    if (!client || client->getLocalPlayer()!=&player) return false;
    auto* sender=&client->getPacketSender();
    std::lock_guard lock(pendingMutex);
    auto& state=PlacementState::getInstance();auto const now=GetTickCount64();
    bool const down=(GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    state.observeEasyMultiPhysicalInput(down);
    if (state.easyMultiPlacementActive() && !state.easyMultiInputActive(down)) return false;
    if (pendingNative && pendingNative->expires<=now) pendingNative.reset();
    if (InputDelivery::busy() || pendingNative || nativeBuildOwner.busy(now)
        || !available.load(std::memory_order_acquire)) return false;
    if (pending && pending->expires <= now) pending.reset();
    if (pending && pending->external) return false;
    // An existing pending AuthInput placement owns this tick; a second
    // legacy placement would change the selected stack and invalidate it.
    // Never report a NEW request as queued while another request owns the
    // AuthInput pipeline. The old behavior silently discarded the new cell.
    if (pending && pending->expires>now && pending->epoch==state.manualInputEpoch()) return false;
    pending.reset();
    auto payload=std::make_unique<InventoryTransactionPacketPayload>(std::move(tx),true);
    pending.emplace(PendingRotation{&player,std::this_thread::get_id(),state.manualInputEpoch(),now+500,
        cell,cellKey,ghostId,slot,item,pitch,yaw,requireNativeRotationSync,
        std::move(payload)});
    if (door) pending->door=*door;
    pending->strictStair=requireStairWarmup && requireNativeRotationSync;
    pending->requiresSneak=requiresSneak;
    pending->explicitRotation=explicitRotation || requireNativeRotationSync;
    pending->session=state.placementSessionEpoch();
    pending->placementClient=&*client;
    pending->placementSender=sender;
    pending->requireVisibility=state.easyMultiMode();
    pending->placementWorld=&player.getLevel();
    pending->placementDimension=static_cast<int>(player.getDimensionId());
    pending->inventorySwapSerial=inventorySwapSerial;
    return true;
}

bool ownsQueuedPlacement(LocalPlayer& player,BlockPos const& cell,unsigned ghostId) {
    auto client=ll::service::getClientInstance();
    auto const slot=player.getSelectedItemSlot();
    if (!client || client->getLocalPlayer()!=&player || slot<0 || slot>=9) return false;
    auto* sender=&client->getPacketSender();
    auto const* world=&player.getLevel();
    int const dimension=static_cast<int>(player.getDimensionId());
    auto const& item=player.getInventory().getItem(slot);
    std::lock_guard lock(pendingMutex);
    auto& state=PlacementState::getInstance();
    return pending && !pending->external && pending->player==&player && pending->cell==cell
        && pending->placementClient==&*client && pending->placementSender==sender
        && pending->placementWorld==world && pending->placementDimension==dimension
        && pending->slot==slot && pending->item.getIdAux()==item.getIdAux()
        && pending->item.mCount==item.mCount && pending->item.mNetIdVariant.get()==item.mNetIdVariant.get()
        && pending->ghostId==ghostId && pending->epoch==state.manualInputEpoch()
        && pending->session==state.placementSessionEpoch() && pending->expires>GetTickCount64();
}

bool rotationPlacementBusy(LocalPlayer const& player) noexcept {
    // An admitted facing-sensitive transaction owns the selected slot while
    // native AuthInput ticks synchronize BDS orientation. Avoid hotbar changes
    // or new placement requests until forwarding, expiration or cancellation.
    std::lock_guard lock(pendingMutex);
    if (InputDelivery::busy()) return true;
    if (!pending) return false;
    auto const now=GetTickCount64();
    auto const epoch=PlacementState::getInstance().manualInputEpoch();
    if (pending->expires<=now || pending->epoch!=epoch) {
        pending.reset();
        return false;
    }
    return pending->player==&player;
}

bool externalRotationPlacementBusy(LocalPlayer const& player) noexcept {
    std::lock_guard lock(pendingMutex);
    if (!pending || !pending->external) return false;
    auto const now=GetTickCount64();
    auto const epoch=PlacementState::getInstance().manualInputEpoch();
    if (pending->expires<=now || pending->epoch!=epoch) {
        pending.reset();
        return false;
    }
    return pending->player==&player;
}

bool queueNativeBuild(NativeBuildRequest request) noexcept {
    if (!available.load(std::memory_order_acquire)
        || request.face>=6 || request.slot<0 || request.slot>=9
        || request.itemCount<=0
        || !std::isfinite(request.pitch) || !std::isfinite(request.yaw)
        || std::fabs(request.pitch)>90.F
        || !std::isfinite(request.clickX) || !std::isfinite(request.clickY)
        || !std::isfinite(request.clickZ)) return false;
    auto client=ll::service::getClientInstance();
    if (!client) return false;
    auto* player=client->getLocalPlayer();
    if (!player || !client->isInGameInputEnabled() || structure::isGuiVisible())
        return false;
    auto& state=PlacementState::getInstance();
    if (!state.enabled() && !state.manualMode() && !state.rangeEnabled()) return false;
    bool const down=(GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    state.observeEasyMultiPhysicalInput(down);
    if (request.mode == static_cast<std::uint8_t>(PlacementMode::EasyMulti)
        && !state.easyMultiInputActive(down)) return false;
    auto const now=GetTickCount64();
    auto const epoch=state.manualInputEpoch();
    std::lock_guard lock(pendingMutex);
    if (pending && pending->expires<=now) pending.reset();
    if (pendingNative && pendingNative->expires<=now) pendingNative.reset();
    if (InputDelivery::busy() || pending || pendingNative
        || nativeBuildOwner.busy(now)
        || nextNativeBuildSerial==std::numeric_limits<std::uint64_t>::max()) return false;
    PendingNativeBuild value{};
    value.serial=++nextNativeBuildSerial;
    value.player=player;
    value.thread=std::this_thread::get_id();
    value.epoch=epoch;
    value.expires=now+500;
    value.request=request;
    pendingNative=value;
    return true;
}

bool nativeBuildBusy(Player const& player) noexcept {
    std::lock_guard lock(pendingMutex);
    auto const now=GetTickCount64();
    if (nativeBuildOwner.busy(now)) return true;
    if (!pendingNative) return false;
    auto const epoch=PlacementState::getInstance().manualInputEpoch();
    if (pendingNative->expires<=now || pendingNative->epoch!=epoch
        || pendingNative->player!=&player) {
        pendingNative.reset();
        return false;
    }
    return true;
}

void cancelNativeBuild() noexcept {
    std::lock_guard lock(pendingMutex);
    pendingNative.reset();
}

bool queueExternalRotationPlacement(LocalPlayer& player, BlockPos const& cell,
    BlockPos const& support, std::uint32_t targetBlockId, uchar face, int slot,
    ItemStack const& item, float pitch, float yaw,
    std::unique_ptr<ComplexInventoryTransaction> tx, std::uint64_t ownerToken,
    std::uint64_t ownerEpoch, std::uint64_t worldGeneration, int dimension,
    std::uint32_t flags, float maxPickRange) {
    if (!available.load(std::memory_order_acquire) || !tx
        || face >= 6 || slot < 0 || slot >= 9
        || !std::isfinite(pitch) || !std::isfinite(yaw)
        || std::fabs(pitch) > 90.F || !ownerToken || !ownerEpoch
        || !std::isfinite(maxPickRange) || maxPickRange <= 0.0F) return false;
    auto client = ll::service::getClientInstance();
    if (!client || client->getLocalPlayer() != &player
        || !client->isInGameInputEnabled() || structure::isGuiVisible()
        || player.getSelectedItemSlot() != slot
        || static_cast<int>(player.getDimensionId()) != dimension) return false;
    auto const& current = player.getInventory().getItem(slot);
    if (current.isNull() || !(current.mNetIdVariant.get() == item.mNetIdVariant.get())) return false;
    auto& region = player.getDimensionBlockSource();
    bool const airTarget = (flags & lholo::flexible_placement_abi::RequestAirTarget) != 0;
    if (!region.getBlock(cell).isAir()) return false;
    if (airTarget) {
        if (support != cell || region.getBlock(cell).mNetworkId != targetBlockId) return false;
    } else if (region.getBlock(support).isAir()
        || region.getBlock(support).mNetworkId != targetBlockId) return false;
    BlockPos const expected{
        support.x + (face == 5 ? 1 : face == 4 ? -1 : 0),
        support.y + (face == 1 ? 1 : face == 0 ? -1 : 0),
        support.z + (face == 3 ? 1 : face == 2 ? -1 : 0),
    };
    if ((!airTarget && expected != cell)
        || (airTarget && support != cell)) return false;

    std::lock_guard lock(pendingMutex);
    auto& state=PlacementState::getInstance();
    bool const down = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    state.observeEasyMultiPhysicalInput(down);
    // EasyMulti yields its external ABI queue in both input states. While RMB
    // is down this admits Flexible; while up EasyMulti is inactive anyway.
    bool const yield = state.easyMultiPlacementActive();
    if ((state.enabled() && !yield) || state.manualMode() || state.rangeEnabled()) return false;
    auto const now=GetTickCount64();
    if (pendingNative && pendingNative->expires<=now) pendingNative.reset();
    if (InputDelivery::busy() || pendingNative || nativeBuildOwner.busy(now)
        || !available.load(std::memory_order_acquire)) return false;
    if (pending && pending->expires <= now) pending.reset();
    if (pending && pending->external) return false;
    if (pending && pending->expires>now && pending->epoch==state.manualInputEpoch()) return false;
    pending.reset();
    auto payload=std::make_unique<InventoryTransactionPacketPayload>(std::move(tx),true);
    pending.emplace(PendingRotation{&player,std::this_thread::get_id(),state.manualInputEpoch(),now+500,
        cell,bridgeCellKey(cell),targetBlockId,slot,item,pitch,yaw,
        (flags & lholo::flexible_placement_abi::RequestRotationSync) != 0,std::move(payload),
        true,support,targetBlockId,face,ownerToken,ownerEpoch,worldGeneration,dimension,flags,
        maxPickRange,airTarget});
    if (yield) state.noteEasyMultiExternalRequest(down);
    traceFlexibleDelivery("queue face=%u yaw=%.2f pitch=%.2f cell=%d,%d,%d rotSync=%d",
        unsigned(face),yaw,pitch,cell.x,cell.y,cell.z,
        (flags & lholo::flexible_placement_abi::RequestRotationSync)!=0);
    return true;
}

bool cancelExternalRotationPlacement(std::uint64_t ownerToken,std::uint64_t ownerEpoch) noexcept {
    cancelLocalPlacementRotations(ownerToken,ownerEpoch);
    std::lock_guard lock(pendingMutex);
    if (!pending || !pending->external || pending->ownerToken != ownerToken
        || pending->ownerEpoch != ownerEpoch) return false;
    pending.reset();
    lastForwardedOrientation.clear();
    return true;
}

void cancelAllExternalRotationPlacements() noexcept {
    cancelLocalPlacementRotations();
    std::lock_guard lock(pendingMutex);
    if (pending && pending->external) pending.reset();
    lastForwardedOrientation.clear();
    pendingNative.reset();
    nativeBuildOwner.cancelScheduled();
}

bool nativeSwapSenderReady() noexcept { return available.load(std::memory_order_acquire); }
bool installRotationDeliveryHook() {
    if (!installLocalPlacementRotationHook()) return false;
    auto const ok=RotationAuthInputHook::hook()==0;
    if (!ok) uninstallLocalPlacementRotationHook();
    available.store(ok,std::memory_order_release);return ok;
}
bool uninstallRotationDeliveryHook() {
    available.store(false,std::memory_order_release);
    // Synchronous detour teardown cannot wait for a future genuine input.
    // If unloaded between start and stop, server-side release is unconfirmed.
    // Never synthesize a tick or transfer the stop to a later session.
    // Whole-hook shutdown must release every native-owned payload. The
    // selective external cancellation API above is the only path that leaves
    // LHolo's own pending request untouched.
    { std::lock_guard lock(pendingMutex); pending.reset(); pendingNative.reset();
      lastForwardedOrientation.clear(); nativeBuildOwner.cancelScheduled(); forcedSneakOwner.reset(); }
    auto const sendRemoved=RotationAuthInputHook::unhook();
    auto const receiveRemoved=uninstallLocalPlacementRotationHook();
    return sendRemoved && receiveRemoved;
}
}
