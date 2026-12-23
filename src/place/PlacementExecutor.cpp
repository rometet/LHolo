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

#include "place/DoorPlacementPlan.h"
#include "place/PlacementExecutor.h"
#include "place/FastPlacementSession.h"
#include "projection/ProjectionPickWorld.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/phys/HitResult.h"

#include "place/PlacementState.h"
#include "place/ManualPlacementRules.h"
#include "place/PlacementDirectionRules.h"
#include "place/PlacementRotation.h"
#include "place/PlacementRotationCandidates.h"
#include "place/PlacementRotationDelivery.h"
#include "place/NativeBuildRouting.h"
#include "place/NativePlacementQa.h"
#include "place/NativeBuildPolicy.h"
#include "place/PlacementSupportPolicy.h"
#include "place/PlacementDispatchResult.h"
#include "place/ProjectionPickTarget.h"
#include "place/EasyPlaceBurstPolicy.h"
#include "place/FloorBandGeometry.h"
#include "plugin/LHolo.h"
#include "place/EasyPlaceTelemetry.h"
#include "place/InventorySwapPhases.h"
#include "place/NativeInventorySwap.h"
#include "mc/world/inventory/network/ItemStackNetManagerClient.h"
#include "mc/world/inventory/network/ItemStackRequestData.h"
#include "mc/world/inventory/transaction/InventoryTransactionManager.h"
#include <chrono>
#include "app/NativeCallbackBoundary.h"
#include "app/HookLifecycle.h"
#include "resourcepacks/WorldPackReloadState.h"
#include "place/VoxelRayAxis.h"
#include "place/PlacementQuantization.h"
#include "projection/core/ProjectionCoordinateBounds.h"
#include "place/PlaceHelper.h"

#include "block/BlockPlacementRules.h"
#include "projection/Projection.h"
#include "structure/StructureLoader.h"

#include "ll/api/mod/NativeMod.h"
#include "ll/api/service/Bedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/network/PacketSender.h"
#include "mc/network/packet/InventoryTransactionPacket.h"
#include "mc/network/packet/MobEquipmentPacket.h"
#include "mc/network/packet/PlayerActionPacket.h"
#include "mc/world/Facing.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/level/GameType.h"
#include "mc/world/ContainerID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/PlayerInventory.h"
#include "mc/world/inventory/transaction/ComplexInventoryTransaction.h"
#include "mc/world/inventory/transaction/InventoryAction.h"
#include "mc/world/inventory/transaction/InventorySource.h"
#include "mc/world/inventory/transaction/InventorySourceType.h"
#include "mc/world/inventory/transaction/InventoryTransaction.h"
#include "mc/world/inventory/transaction/InventoryTransactionItemGroup.h"
#include "mc/world/inventory/transaction/ItemUseInventoryTransaction.h"
#include "mc/world/item/ItemInstance.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemDescriptor.h"
#include "mc/world/item/HandSlot.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Tick.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/level/block/SlabBlock.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/nbt/Tag.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <string_view>
#include <tuple>
#include <vector>
#include <variant>

namespace lholo::place {
namespace fast {
static bool const compareLegacy=[] {
    char value[2]{};
    return GetEnvironmentVariableA("LHOLO_FAST_LEGACY",value,2)==1 && value[0]=='1';
}();
bool legacy() noexcept { return compareLegacy; }
}

namespace {

using detail::PlacementContext;

auto& placementState() {
    return detail::PlacementState::getInstance();
}
constexpr int kHotbarSlots = 9;
constexpr int kInventorySlots = 36;
// A cell that was just placed must not be re-targeted until the server applies
// it and the correction scan catches up. This window prevents hammering one
// cell; new cells along the ray are placed immediately (bounded by the tick).
constexpr std::uint64_t kCellLockMs = 500;
// Placement admission is owned by the action/tick budget and the recent-cell
// lock, not by a wall-clock floor between unrelated valid cells.
// Backoff for a rejected inventory swap. Without it a failed swap retries every
// tick and spams the server.
constexpr std::uint64_t kSwapRetryMs = 200;
// A packet/applied-slot event may continue an exchange only for a short, bounded
// time. A late echo must never revive an old aim after the player moved on.
constexpr std::uint64_t kInventoryResumeExpiryMs = 1000;

// The simulation callback owns placement state. InventorySlot/Content handler
// thread affinity has not been measured in the live client. Compare against the
// observed tick thread before any engine access; foreign callbacks only publish
// one copied request for the next simulation tick.
std::atomic<std::uint32_t> gGameTickThread{};
std::atomic_bool          gTickActive{};
// Set only while the executor is running a continuation from an applied-slot
// event. It must not start another inventory exchange from inside packet
// handling; the next normal tick remains the fallback.
thread_local bool tEventResumeActive{};
thread_local std::uint64_t tSwapTraceSerial{};
// Bound expensive getPlacementBlock planning in range mode. Complex/directional
// candidates keep the old tight budget; ordinary opaque full blocks use a wider
// cheap budget so a cluster of impossible oriented blocks cannot starve them.
constexpr int           kRangePlanBudgetPerTick     = 16;
constexpr int           kRangeFastPlanBudgetPerTick = 64;
// R13: one oriented cell may ask native prediction for up to 12 candidate
// rotations. Keep a separate cap so impossible directional cells cannot
// stall other work in the same range-placement tick.
constexpr int           kRangeRotationPlanBudgetPerTick = 4;
// Failed plans are not negatively cached: a changed support or aim may become
// legal on the very next tick, and a stable invalid plan is already bounded by
// the per-tick planning budget.
// A pending first-block request expires if it cannot be fulfilled this long
// after the press, so a stale click never places a block later.
constexpr std::uint64_t kManualRequestTimeoutMs = 400;


std::int64_t packBlockPos(BlockPos const& p) {
    // Pack in unsigned space. Shifting a signed value into bit 63 is UB even
    // though the bit layout itself is intentional.
    auto const x = static_cast<std::uint64_t>(static_cast<std::int64_t>(p.x))
        & 0x3FFFFFFULL;
    auto const z = static_cast<std::uint64_t>(static_cast<std::int64_t>(p.z))
        & 0x3FFFFFFULL;
    auto const y = static_cast<std::uint64_t>(static_cast<std::int64_t>(p.y))
        & 0xFFFULL;
    return static_cast<std::int64_t>((x << 38U) | (z << 12U) | y);
}

bool recentlyPlaced(BlockPos const& cell, std::uint64_t now) {
    return placementState().recentPlacementActive(packBlockPos(cell), now);
}

void markPlaced(BlockPos const& cell, std::uint64_t now) {
    placementState().recordRecentPlacement(packBlockPos(cell), now, now + kCellLockMs);
}

void consumeBrokenProjectionCells(LocalPlayer& player, std::uint64_t now) {
    auto const brokenCells = projection::takeBrokenProjectionCells(player);
    auto const cooldownSeconds = placementState().autoPlacementBreakCooldownSeconds();

    auto const cooldownMs = static_cast<std::uint64_t>(cooldownSeconds) * 1'000;
    for (auto const& broken : brokenCells) {
        // Use the event timestamp, not the consumption timestamp. Events held
        // while placement is inactive therefore still expire after the
        // configured real-time duration and never restart when placement resumes.
        auto const key=packBlockPos(BlockPos{broken.x, broken.y, broken.z});
        // Do not mistake the user's active mining input for a rejected prediction.
        if ((GetAsyncKeyState(VK_LBUTTON)&0x8000)==0
            && placementState().consumeLocalPlacementRollback(key,broken.destroyedAt,now)) {
            LHolo::getInstance().getSelf().getLogger().debug("EASYPLACE_LOCAL_ROLLBACK cell=({},{},{})",broken.x,broken.y,broken.z);
            continue;
        }
        if (cooldownSeconds<=0 || now<broken.destroyedAt || now - broken.destroyedAt >= cooldownMs) continue;
        placementState().suppressAutoPlacement(
            packBlockPos(BlockPos{broken.x, broken.y, broken.z}),
            broken.destroyedAt + cooldownMs
        );
    }
}

void updateAimedProjectedBlockName(Block const* block) {
    placementState().setAimedProjectedBlockName(
        block ? block->buildDescriptionName() : std::string{}
    );
}

struct ItemFind {
    int             slot;
    ItemStack const* item;
};

// Bedrock has one vanilla sticky-piston inventory item (the block's facing,
// extended and powered states are not item variants). A block-derived stack
// may have a different combined ID/aux than the actual held stack. For this
// one block, require the canonical item name instead of trusting ID/aux;
// never match an ordinary piston or relax identity for other families.
bool matchesStickyPistonInventoryName(ItemStack const& held, Block const& ghost) {
    return !held.isNull()
        && ghost.getTypeName() == "minecraft:sticky_piston"
        && held.getTypeName() == "minecraft:sticky_piston";
}

// Reuse material already held in the active hotbar before searching other
// stacks. Other materials retain the existing combined item/aux identity;
// piston facing is always verified separately by native placement prediction.
bool matchesPlacementItem(ItemStack const& held, Block const& ghost,
    ItemStack const& exactWant, ItemStack const& neutralWant) {
    if (ghost.getTypeName() == "minecraft:sticky_piston")
        return matchesStickyPistonInventoryName(held, ghost);
    if (detail::isNamedVanillaLeaves(ghost.getTypeName()))
        return !held.isNull() && held.getTypeName() == ghost.getTypeName();
    if (ghost.getTypeName()=="minecraft:glow_lichen")
        return !held.isNull() && held.getTypeName()=="minecraft:glow_lichen";
    return !held.isNull() &&
        ((!exactWant.isNull() && held.getIdAux() == exactWant.getIdAux()) ||
         (!neutralWant.isNull() && held.getIdAux() == neutralWant.getIdAux()));
}
constexpr uchar kInvalidFace = std::numeric_limits<uchar>::max();

bool validFace(uchar face) {
    return face < 6;
}

BlockPos neighborOf(BlockPos const& position, uchar face) {
    if (!validFace(face)) return position;
    return position + Facing::DIRECTION()[face];
}

uchar oppositeFace(uchar face) {
    if (!validFace(face)) return kInvalidFace;
    return Facing::OPPOSITE_FACING()[face];
}

PlacementContext makePlacementContext(Vec3 const& eye, Vec3 const& view, float reach) {
    auto const quantize = [](float value, float scale) {
        return static_cast<int>(std::lround(value * scale));
    };
    return {
        eye,
        reach * reach,
        detail::quantizePlacementEye(eye.x),
        detail::quantizePlacementEye(eye.y),
        detail::quantizePlacementEye(eye.z),
        quantize(view.x, 32.0f),
        quantize(view.y, 32.0f),
        quantize(view.z, 32.0f),
    };
}

// Find an inventory slot holding the item that places `block`. Match on item +
// aux only (ignoring block/placement data): a plain inventory comparator or
// redstone item carries no placement state, so the stricter
// sameItemAndAuxAndBlockData never matched a ghost that does.
//
// Round 4: the whole hotbar is searched before the backpack. The previous code
// only checked the selected slot and then scanned slots 0..35; for manual
// placement a backpack stack whose exact identity matched could win over a
// perfectly usable hotbar stack with the neutral identity, forcing a server
// inventory exchange (and its 200 ms safety wait) for every placement. Reusing
// a compatible hotbar stack is both faster and safer.
template <class Stack> int swapCount(Stack const& stack);
ItemFind findItemSlot(Player& player, Block const& block, bool* protectedMatch = nullptr) {
    if (protectedMatch) *protectedMatch = false;
    ItemStack const neutralWant = block::makePlacementItem(block);
    std::optional<ItemStack> manual;
    if (placementState().manualMode()) manual.emplace(block::makeManualPlacementItem(block));
    auto const& exactWant = manual ? *manual : neutralWant;
    auto& inventory = player.getInventory();
    auto const selected = player.getSelectedItemSlot();
    if (selected >= 0 && selected < kHotbarSlots && !fast::locked(selected)) {
        auto const& held = inventory.getItem(selected);
        if (matchesPlacementItem(held, block, exactWant, neutralWant))
            return {selected, &held};
    }

    // Retain a compatible hand, otherwise minimize refills without moving
    // backpack items ahead of the hotbar or changing manual placement order.
    bool const ordinary=placementState().placementMode()==PlacementMode::Easy;
    auto bestMatch=[&](int begin,int end,auto matches) -> ItemFind {
        int const best = fast::bestInTier(begin,end,-1,
            [&](int i){return swapCount(inventory.getItem(i));},
            [&](int i,int) {
                auto const& item=inventory.getItem(i);
                if (item.isNull() || !matches(item)) return false;
                if (!fast::locked(i)) return true;
                if (protectedMatch) *protectedMatch=true;
                return false;
            },ordinary);
        return {best,best<0 ? nullptr : &inventory.getItem(best)};
    };
    // Sticky pistons must not accidentally match an ordinary piston through a
    // runtime combined-ID collision or a bad block->item conversion. Resolve
    // the one exact canonical vanilla name, preferring the hotbar.
    if (block.getTypeName() == "minecraft:sticky_piston" || block.getTypeName()=="minecraft:glow_lichen"
        || detail::isNamedVanillaLeaves(block.getTypeName())) {
        auto matches=[&](ItemStack const& item){return matchesPlacementItem(item,block,exactWant,neutralWant);};
        auto hotbar=bestMatch(0,kHotbarSlots,matches);
        return hotbar.item ? hotbar : bestMatch(kHotbarSlots,kInventorySlots,matches);
    }

    auto const findByIdentity = [&](int begin, int end,
            ItemStack const& want) -> ItemFind {
        if (want.isNull()) return {-1, nullptr};
        return bestMatch(begin,end,[&](ItemStack const& item){return item.getIdAux()==want.getIdAux();});
    };
    auto const findCompatible = [&](int begin, int end) -> ItemFind {
        // First preserve the exact native Block -> Item conversion used by
        // manual placement, including any true material aux value.
        if (auto exact = findByIdentity(begin, end, exactWant); exact.slot >= 0) {
            return exact;
        }
        // Direction/open/powered block states are not inventory variants.
        // Some 26.51 Block -> Item conversions nevertheless expose a
        // state-derived aux, which made a normal hopper/torch/trapdoor stack
        // look "missing". Fall back to the neutral placement item only after
        // the exact lookup in the same slot range failed.
        if (!neutralWant.isNull()
            && (exactWant.isNull() || neutralWant.getIdAux() != exactWant.getIdAux())) {
            if (auto neutral = findByIdentity(begin, end, neutralWant);
                neutral.slot >= 0) {
                return neutral;
            }
        }
        return {-1, nullptr};
    };

    if (auto hotbar = findCompatible(0, kHotbarSlots); hotbar.slot >= 0) {
        return hotbar;
    }
    if (auto backpack = findCompatible(kHotbarSlots, kInventorySlots);
        backpack.slot >= 0) {
        return backpack;
    }
    return {-1, nullptr};
}

// Range placement may inspect hundreds of cells in one tick. Index the 36
// inventory slots once by the official combined item/aux key, then verify the
// final match with sameItemAndAux so hash collisions cannot select a wrong item.
using InventorySnapshot = std::unordered_multimap<int, ItemFind>;

InventorySnapshot snapshotInventory(Player& player) {
    InventorySnapshot snapshot;
    snapshot.reserve(kInventorySlots);
    auto& inventory = player.getInventory();
    for (int slot = 0; slot < kInventorySlots; ++slot) {
        auto const& item = inventory.getItem(slot);
        if (!fast::locked(slot) && !item.isNull()) snapshot.emplace(item.getIdAux(), ItemFind{slot, &item});
    }
    return snapshot;
}

ItemFind findItemSlot(InventorySnapshot const& snapshot, Block const& block,
                      ItemFind selectedItem = {-1, nullptr}) {
    ItemStack const neutralWant = block::makePlacementItem(block);
    std::optional<ItemStack> manual;
    if (placementState().manualMode()) manual.emplace(block::makeManualPlacementItem(block));
    auto const& exactWant = manual ? *manual : neutralWant;
    // Snapshot iteration is unordered. Always respect hotbar priority, then
    // use the fullest stack with a stable slot tie-breaker.
    auto better = [](ItemFind candidate, ItemFind best) {
        if (!best.item) return true;
        bool const hotbar = candidate.slot < kHotbarSlots;
        if (hotbar != (best.slot < kHotbarSlots)) return hotbar;
        int const count = swapCount(*candidate.item), previous = swapCount(*best.item);
        return count == previous ? candidate.slot < best.slot : fast::preferStack(count,previous);
    };
    if (selectedItem.slot >= 0 && selectedItem.slot < kHotbarSlots
        && !fast::locked(selectedItem.slot) && selectedItem.item
        && matchesPlacementItem(*selectedItem.item, block, exactWant, neutralWant)) {
        return selectedItem;
    }

    // Range placement uses the same canonical sticky-piston identity as
    // single-cell Easy Place. Do not accept an ordinary piston by ID accident.
    if (block.getTypeName() == "minecraft:sticky_piston" || block.getTypeName()=="minecraft:glow_lichen"
        || detail::isNamedVanillaLeaves(block.getTypeName())) {
        ItemFind best{-1, nullptr};
        for (auto const& [key, candidate] : snapshot) {
            (void)key;
            if (candidate.item && matchesPlacementItem(*candidate.item, block, exactWant, neutralWant)
                && better(candidate,best)) best = candidate;
        }
        return best;
    }

    auto const findByIdAux = [&](ItemStack const& want, int begin, int end) -> ItemFind {
        if (want.isNull()) return {-1, nullptr};
        auto const [first, last] = snapshot.equal_range(want.getIdAux());
        ItemFind best{-1, nullptr};
        for (auto it = first; it != last; ++it) {
            auto const& candidate = it->second;
            if (!candidate.item || candidate.slot < begin || candidate.slot >= end) continue;
            if (candidate.item->getIdAux() != want.getIdAux()) continue;
            if (better(candidate,best)) best = candidate;
        }
        return best;
    };
    auto const findCompatible = [&](int begin, int end) -> ItemFind {
        if (auto exact = findByIdAux(exactWant, begin, end); exact.slot >= 0) return exact;
        if (!neutralWant.isNull()
            && (exactWant.isNull() || neutralWant.getIdAux() != exactWant.getIdAux())) {
            if (auto neutral = findByIdAux(neutralWant, begin, end);
                neutral.slot >= 0) {
                return neutral;
            }
        }
        return {-1, nullptr};
    };

    // Same hotbar-first rule as single-cell Easy Place: an existing hotbar
    // stack avoids a server inventory exchange and its retry floor.
    if (auto hotbar = findCompatible(0, kHotbarSlots); hotbar.slot >= 0) {
        return hotbar;
    }
    if (auto backpack = findCompatible(kHotbarSlots, kInventorySlots);
        backpack.slot >= 0) {
        return backpack;
    }
    return {-1, nullptr};
}

// Server-synced slot exchange expressed as a legacy NormalTransaction: both
// slots swap their items, so it stays valid whether the target slot is empty
// or occupied, and the server keeps its item-stack-net bookkeeping consistent
// (unlike a direct container mutation, which the net manager reverts).
// True means a packet reached the sender call, not server acceptance/apply.
bool sendInventorySwap(int fromSlot, int toSlot, ItemStack const& fromItem, ItemStack const& toItem) {
    if (fast::locked(toSlot) || fast::locked(fromSlot)) return false;
    // A continuation runs after an applied inventory packet. It may place the
    // material that just arrived, but it must never start another exchange from
    // inside the packet handler. The next normal game tick is the fallback.
    if (tEventResumeActive) return false;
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

template<class Stack>
bool hasPlacementData(Stack const& item) {
    if constexpr (requires { item.mUserData; }) return static_cast<bool>(item.mUserData);
    else return !item.userData.empty();
}

// Round 7: how many hotbar slots carry the same combined item identity. Used
// only to prefer a lossless eviction when the hotbar is full: evicting one copy
// leaves another copy still in the bar, so the set of distinct held materials
// does not shrink. A backpack copy does not count, because moving the hotbar
// stack next to it would remove that material from the bar. This never changes
// placement identity matching.
int hotbarCopyCount(Player& player, ItemStack const& item) {
    if (item.isNull()) return 0;
    auto& inventory = player.getInventory();
    int copies = 0;
    for (int slot = 0; slot < kHotbarSlots; ++slot) {
        auto const& other = inventory.getItem(slot);
        if (!fast::locked(slot) && !other.isNull() && !hasPlacementData(other)
            && other.getIdAux() == item.getIdAux()) ++copies;
    }
    return copies;
}

// Round 7: tools, weapons, armor, food, buckets, projectiles and utility items
// are not Easy Place building materials. A completely full hotbar must never
// push one of these into the backpack while a block stack could be evicted
// instead. The classification is read-only. A descriptor that resolves a real
// Block is always a building candidate; an unresolved descriptor is protected
// (falls back to the old held-slot behaviour) rather than guessed as evictable.
bool isNonBuildingHotbarItem(ItemStack const& item) {
    if (item.isNull()) return true;
    if(detail::isProtectedUtilityName(item.getTypeName()))return true;
    auto const descriptor = item.getDescriptor();
    if (descriptor.getBlock()) return false;
    Item const* const definition = descriptor.getItem();
    if (!definition) return true;
    return definition->isDamageable() || definition->isFood()
        || definition->isBucket() || definition->isThrowable()
        || definition->isDye() || definition->isFertilizer()
        || definition->isPattern();
}

// Pick which hotbar slot a backpack item should swap into. Prefer an empty slot
// so the player's held items are never evicted, and so two materials never
// thrash through a single slot: each lands in its own empty slot and stays
// there (next tick it is already in the bar, no further swap).
//
// Easy and Range keep the hand and recent materials hot. Never automatically
// displace a custom stack (e.g. a filled shulker) to make room.
int chooseHotbarSwapTarget(Player& player, bool preferRecentFreeSlot) {
    auto& inventory = player.getInventory();
    // An empty selected slot avoids a second selected-slot round trip.
    auto const selected = player.getSelectedItemSlot();
    int const empty=fast::emptySlot(selected,[&](int i){return inventory.getItem(i).isNull();});
    if (empty>=0) return empty;
    if (!preferRecentFreeSlot) {
        // Preserve the established selected-slot route when it is safe.
        if(selected>=0 && selected<kHotbarSlots && !fast::locked(selected) && !isNonBuildingHotbarItem(inventory.getItem(selected)))return selected;
        for(int slot=0;slot<kHotbarSlots;++slot)
            if(!fast::locked(slot) && !isNonBuildingHotbarItem(inventory.getItem(slot)))return slot;
        return -1;
    }
    auto const history=placementState().materialHistory();
    auto const now=GetTickCount64();
    return fast::replacementSlot(selected,
        [&](int i){
            auto const& item = inventory.getItem(i);
            return !hasPlacementData(item) && !isNonBuildingHotbarItem(item);
        },
        [&](int i){return hotbarCopyCount(player,inventory.getItem(i))>=2;},
        [&](int i){
            auto const& item=inventory.getItem(i);
            return std::tuple{placementState().placementMode()==PlacementMode::Easy
                && history.recurring(item.getIdAux(),now), placementState().hotbarSlotUsedAt(i),swapCount(item)};
        });
}

// As soon as a server-synchronized transfer is sent to a spare empty hotbar
// slot, select that slot in parallel with the inventory swap. Waiting until
// the server's inventory echo to select it incurs a second network hop for
// the selected-slot update. Never place from the still-empty slot here:
// the normal tick code waits for the actual inventory after-image first.
// A full-hotbar exchange targets an occupied slot, so it is selected on the
// confirmed placement tick instead (same tick as the placement, not an extra
// tick). Round 4 uses the verified PlayerInventory::selectSlot path: the plain
// Player::setSelectedSlot setter can silently do nothing on 26.60, which made
// the preselection a no-op and delayed the placement by an equipment round trip.
bool selectActualHotbarSlot(LocalPlayer& player, int slot);

void preselectPendingEmptyHotbarSlot(LocalPlayer& player,int hotbarSlot) {
    if(hotbarSlot<0 || hotbarSlot>=kHotbarSlots
        || hotbarSlot==player.getSelectedItemSlot())return;
    if(!player.getInventory().getItem(hotbarSlot).isNull())return;
    (void)selectActualHotbarSlot(player,hotbarSlot);
}

// The canonical selected-slot field is PlayerInventory::mSelected (the
// implementation of Player::getSelectedItemSlot() reads that field). On a
// native client, Player::setSelectedSlot() can return without changing it;
// the 2026-11-13 live probe counted selectMismatch=55/55. Use the actual
// PlayerInventory::selectSlot API, then verify its result before any network
// notification or placement. Never attempt a build using a stale item.
bool selectActualHotbarSlot(LocalPlayer& player, int slot) {
    if (slot<0 || slot>=kHotbarSlots) return false;
    if (player.getSelectedItemSlot()==slot) return true;
    auto const& supplies=player.mInventory.get();
    if (!supplies || !supplies->selectSlot(slot,ContainerID::Inventory))
        return false;
    return player.getSelectedItemSlot()==slot;
}

// The Bedrock client sends MobEquipment (not PlayerHotbar) when the hotbar
// selection changes. Explicitly publish the selected item BEFORE the native
// build call for this experimental mixed-material same-tick sequence. The
// server remains authoritative; this is a transmission, not an acceptance.
bool sendEquipmentBeforeNativeBuild(LocalPlayer& player, int slot, ItemStack const& item) {
    auto client=ll::service::getClientInstance();
    if (!client || client->getLocalPlayer()!=&player
        || slot<0 || slot>=kHotbarSlots || item.isNull()) return false;
    MobEquipmentPacket packet(MobEquipmentPacketPayload(
        player.getRuntimeID(),item,slot,slot,ContainerID::Inventory
    ));
    if (detail::fastSend) detail::fastSend->equipment=&packet;
    client->getPacketSender().sendToServer(packet);
    if (detail::fastSend) detail::fastSend->equipment=nullptr;
    return true;
}

// Inventory acknowledgements are observed through both local slot images. A
// completed swap may unlock the next material immediately rather than waiting
// out the former unconditional 200ms throttle. A missing/rejected response
// still cannot trigger a duplicate swap before the retry timeout.
template <class Stack>
int swapCount(Stack const& stack) {
    if (stack.isNull()) return 0;
    if constexpr (requires { stack.mCount; }) return static_cast<int>(stack.mCount);
    else return stack.count; // Portable fixture stack.
}
// Only the serialized item copy is adjusted. Never mutate the player's real
// inventory; server reconciliation remains authoritative.
template <class Stack>
void setBurstPacketItemCount(Stack& stack, int count) {
    if constexpr (requires { stack.mCount; }) {
        stack.mCount = static_cast<decltype(stack.mCount)>(count);
    } else {
        stack.count = count; // Portable fixture stack.
    }
}
int swapAux(ItemStack const& stack) {
    return stack.isNull() ? -1 : stack.getIdAux();
}
template <class Stack>
std::string swapUserData(Stack const& stack) {
    if constexpr (requires { stack.mUserData; })
        return stack.mUserData ? stack.mUserData->toSnbt() : std::string{};
    else return stack.userData; // Explicit portable identity boundary.
}
template <class Stack>
std::uint32_t swapBlockId(Stack const& stack) {
    return stack.mBlock ? static_cast<std::uint32_t>(stack.mBlock->mNetworkId) : 0U;
}
template <class Stack>
std::pair<int, int> swapNetIdentity(Stack const& stack) {
    if constexpr (requires { stack.mNetIdVariant; }) {
        auto const& variant = stack.mNetIdVariant.get().mVariant.get();
        return {static_cast<int>(variant.index()),
            std::visit([](auto const& id) { return static_cast<int>(id.mRawId); }, variant)};
    } else return {0, stack.netId}; // Never creates/rewrites a net ID.
}
// Normal client-owned Legacy transaction. Never alter a server-authoritative response.
// A real client legacy scope owns the exchange; no synthetic packet or net ID.
enum class LegacySwapAccess { Available, Unsupported, Busy };
#ifndef LHOLO_FIXTURE_NATIVE_SWAP
LegacySwapAccess legacySwapAccess(LocalPlayer& player) {
    namespace qa = detail::native_inventory_swap;
    if (qa::failed || qa::capturing || tEventResumeActive
        || player.mTransactionManager.get().mCurrentTransaction.get()) return LegacySwapAccess::Busy;
    auto* base = player.mItemStackNetManager.get();
    if (!base) return LegacySwapAccess::Unsupported;
    if (!base->mIsClientSide || static_cast<ItemStackNetManagerClient*>(base)->mRequest.get())
        return LegacySwapAccess::Busy;
    return base->mIsEnabled ? LegacySwapAccess::Available : LegacySwapAccess::Unsupported;
}

bool tryNativePredictedSwap(LocalPlayer& player, int sourceSlot, int targetSlot) {
    if (fast::locked(targetSlot)) return false;
    namespace qa = detail::native_inventory_swap;
    if (!qa::nativeSwapEnabled(player) || legacySwapAccess(player) != LegacySwapAccess::Available
        || sourceSlot < kHotbarSlots || sourceSlot >= kInventorySlots
        || targetSlot < 0 || targetSlot >= kHotbarSlots) return false;
    auto* base = player.mItemStackNetManager.get();
    auto& tx = player.mTransactionManager.get();
    auto& inventory = player.getInventory();
    ItemStack incoming = inventory.getItem(sourceSlot);
    ItemStack outgoing = inventory.getItem(targetSlot);
    if (incoming.isNull()) return false;
    auto client = ll::service::getClientInstance();
    if (!client || client->getLocalPlayer() != &player) return false;
    auto& log = LHolo::getInstance().getSelf().getLogger();
    auto started = std::chrono::steady_clock::now();
    struct Capture { Capture(){qa::capturing=true;qa::normalSends=0;} ~Capture(){qa::capturing=false;} } capture;
    bool touched = false;
    try {
        {
            auto scope = base->_tryBeginClientLegacyTransactionRequest();
            if (!base->mLegacyTransactionRequestId->mRawId) {
                // No slot was written yet, so this is a refusal, not an
                // ambiguous exchange: report it and leave placement usable.
                log.warn("ZERO_SWAP no native legacy scope; request refused before mutation");
                return false;
            }
            touched = true;
            inventory.$setItem(sourceSlot, outgoing);
            inventory.$setItem(targetSlot, incoming);
            if (tx.mCurrentTransaction.get()) player.updateInventoryTransactions();
        }
        auto equal = [](ItemStack const& a, ItemStack const& b) {
            if (a.isNull() || b.isNull()) return a.isNull() && b.isNull();
            return a.matchesItem(b) && swapCount(a)==swapCount(b) && swapUserData(a)==swapUserData(b);
        };
        bool const image = equal(inventory.getItem(sourceSlot),outgoing) && equal(inventory.getItem(targetSlot),incoming);
        bool const ready = image && qa::normalSends==1 && !tx.mCurrentTransaction.get();
        log.debug("ZERO_SWAP source={} target={} normalSends={} localImage={} ready={} us={}", sourceSlot,targetSlot,qa::normalSends,image,ready,
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count());
        if (!ready) { qa::failed = true; log.warn("Native inventory exchange uncertain; placement paused"); return false; }
        qa::awaitingPlace = true;
        return true;
    } catch (...) {
        qa::failed = true;
        log.warn("Native inventory exchange exception; placement paused; touched={}",touched);
        return false;
    }
}
#endif
// Strict target proof for event/same-tick continuation. Normal tick reconciliation
// retains the established consumed/moved-stack semantics below. A mismatching
// net ID may be legitimate server reassignment: it waits for the normal tick,
// never substitutes a guessed ID. Source partial images are diagnostic, not ACKs.
bool exactResumeTarget(Player& player, detail::InventorySwapReceipt const& receipt,
                       std::uint64_t now) {
    using R = telemetry::SwapReason;
    auto reason = [&](R r) { telemetry::swapPhases().reason(receipt.serial, r); };
    if (!receipt.exactIdentityCaptured) {
        reason(R::MissingIdentity);
        return false;
    }
    if (now < receipt.issuedAt || receipt.sourceSlot < kHotbarSlots
        || receipt.sourceSlot >= kInventorySlots || receipt.targetSlot < 0
        || receipt.targetSlot >= kHotbarSlots) return false;
    auto const& inventory = player.getInventory();
    auto const& source = inventory.getItem(receipt.sourceSlot);
    auto const& target = inventory.getItem(receipt.targetSlot);
    if (swapAux(source) != receipt.outgoingAux) reason(R::SourceIdentity);
    else if (swapCount(source) != receipt.outgoingCount) reason(R::SourceCount);
    bool valid = true;
    if (target.isNull() || target.getId() != receipt.incomingItemId
        || swapAux(target) != receipt.incomingAux
        || target.getAuxValue() != receipt.incomingItemAux
        || swapBlockId(target) != receipt.incomingBlockId
        || swapUserData(target) != receipt.incomingUserData) {
        reason(R::TargetIdentity); valid = false;
    }
    if (swapCount(target) != receipt.incomingCount) {
        reason(R::TargetCount); valid = false;
    }
    if (receipt.exactIdentityCaptured
        && swapNetIdentity(target) != std::pair{receipt.incomingNetKind, receipt.incomingNetId}) {
        reason(R::TargetNetId); valid = false;
    }
    if (valid) telemetry::swapPhases().mark(receipt.serial, telemetry::SwapPhase::AfterImage, now);
    return valid;
}
// Read-only proof that a server-synchronized exchange is reflected locally.
// The target may legitimately differ from the original incoming count if part
// of that stack was already placed/consumed, so exact incoming equality is not
// required once the target no longer holds the outgoing stack.
bool inventorySwapAfterImage(Player& player,
                             detail::InventorySwapReceipt const& receipt,
                             std::uint64_t now, bool trustTargetAfterImage) {
    // The receipt's before-image is captured when the packet is sent. Equal
    // timestamps are legitimate for a local/integrated apply that completes
    // synchronously; matching the live stack still authorizes the continuation.
    if (now < receipt.issuedAt) return false;
    auto const& inventory=player.getInventory();
    auto const& source=inventory.getItem(receipt.sourceSlot);
    auto const& target=inventory.getItem(receipt.targetSlot);
    bool const sourceHasOutgoing = swapAux(source)==receipt.outgoingAux
        && swapCount(source)==receipt.outgoingCount;
    bool const targetStillOutgoing = swapAux(target)==receipt.outgoingAux
        && swapCount(target)==receipt.outgoingCount;
    bool const targetHasIncoming = swapAux(target)==receipt.incomingAux
        && swapCount(target)>=1;
    // Ordinary Easy may also accept the target after-image alone: before the
    // request that slot could not hold the incoming identity (findItemSlot
    // would have used that hotbar stack instead of asking for an exchange).
    // Requiring the source stack too forced a full retry-floor wait when the
    // player moved the evicted stack. The other placement modes retain the
    // stricter two-slot proof. This rests on the NormalTransaction being
    // applied atomically server-side: a local partial image is reconciled by
    // the next authoritative inventory sync, and the retry floor still covers
    // a request that never applied.
    return (trustTargetAfterImage && targetHasIncoming)
        || (sourceHasOutgoing && (targetHasIncoming || !targetStillOutgoing));
}

enum class PendingInventorySwap { None, Waiting, Settled };

// A receipt and its retry floor are one unit: the 200 ms floor exists only
// while the request is unconfirmed. Reconcile the receipt at every eligible
// tick instead of only when the next exchange is requested. Previously, once a
// completed exchange was followed by the incoming stack being used up (or the
// evicted source stack being moved), neither after-image could corroborate it
// any more; the stale floor then delayed the *next* material by up to 200 ms
// even though the exchange itself had completed long before. A genuinely
// in-flight or rejected request still returns Waiting and keeps the floor.
PendingInventorySwap reconcilePendingInventorySwap(
    Player& player, std::uint64_t now, bool trustTargetAfterImage
) {
    auto& state=placementState();
    auto const receipt=state.pendingInventorySwap();
    if (!receipt) return PendingInventorySwap::None;
    bool const observed=inventorySwapAfterImage(player,*receipt,now,trustTargetAfterImage);
    if (!observed && now < receipt->retryAt) {
        return PendingInventorySwap::Waiting;
    }
    if (trustTargetAfterImage) {
        if (observed) state.observeSwapDelay(*receipt,now);
        else state.observeSwapTimeout(*receipt,now);
    }
    // Completed, or the bounded retry window expired. Clearing the receipt also
    // clears its scheduling floor, so neither outcome can delay a later swap.
    state.clearInventorySwap();
    return PendingInventorySwap::Settled;
}

bool canSendAnotherInventorySwap(Player& player, std::uint64_t now,
                                 bool trustTargetAfterImage) {
    if (reconcilePendingInventorySwap(player,now,trustTargetAfterImage)
        == PendingInventorySwap::Waiting) return false;
    return now >= placementState().nextSwapAt();
}
detail::InventorySwapReceipt makeSwapReceipt(int sourceSlot, int targetSlot,
    ItemStack const& incoming, ItemStack const& outgoing, std::uint64_t now) {
    detail::InventorySwapReceipt receipt{};
    receipt.sourceSlot = sourceSlot; receipt.targetSlot = targetSlot;
    receipt.incomingAux = swapAux(incoming); receipt.incomingCount = swapCount(incoming);
    receipt.outgoingAux = swapAux(outgoing); receipt.outgoingCount = swapCount(outgoing);
    receipt.issuedAt = now;
    receipt.retryAt = now + (placementState().placementMode()==PlacementMode::Easy
        ? placementState().swapRetryWindow() : kSwapRetryMs);
    receipt.incomingItemId = incoming.getId();
    receipt.incomingItemAux = incoming.getAuxValue();
    receipt.incomingBlockId = swapBlockId(incoming);
    receipt.incomingUserData = swapUserData(incoming);
    auto const net = swapNetIdentity(incoming);
    receipt.incomingNetKind = net.first; receipt.incomingNetId = net.second;
    receipt.exactIdentityCaptured = true;
    return receipt;
}

// A projected ghost cell the player aims at: the cell itself, the real block
// to place against, the face such that at.neighbor(face) == cell, and the
// expected block that fills the cell.
struct ProjectionTarget {
    BlockPos     cell;
    BlockPos     at;
    uchar        face;
    Block const* block;
    Vec3         clickPos{};  // Exact click point; chosen to reproduce the ghost.
    std::optional<detail::PlacementInteractionAngles> interactionRotation{};
    bool requireNativeRotationSync{}; // fail-closed stairs; never spoof movement/head
    bool floorBand{}; // geometry only; the same executor sends wall and floor cells
    detail::NativeOrientationClass orientationClass{detail::NativeOrientationClass::Unknown};
    bool itemSpecificPrediction{};
    std::optional<BlockPos> rayAnchor{};
    std::optional<detail::DoorPlacementPlan> door{};
};

// Capture value-only continuation context for the exchange that has just been
// sent. No engine pointer is retained: the event path re-reads the local player,
// live inventory, projection ray and mode before dispatching anything.
void armInventoryResume(Player& player, ProjectionTarget const& target,
                        detail::InventorySwapReceipt const& receipt,
                        bool ordinaryEasy) {
    // Range/Manual/Fast Easy keep the original next-tick fallback. Capturing a
    // ticket for them would only leave unreachable transient state behind.
    if (!ordinaryEasy) return;
    if (receipt.serial == 0 || !target.block) return;
    detail::InventoryResumeTicket ticket{};
    ticket.serial = receipt.serial;
    ticket.sourceSlot = receipt.sourceSlot;
    ticket.targetSlot = receipt.targetSlot;
    ticket.incomingAux = receipt.incomingAux;
    ticket.incomingCount = receipt.incomingCount;
    ticket.issuedAt = receipt.issuedAt;
    ticket.expiresAt = receipt.issuedAt + kInventoryResumeExpiryMs;
    ticket.dimension = player.getDimensionId();
    ticket.mode = static_cast<std::uint8_t>(placementState().placementMode());
    ticket.playerRuntimeId = static_cast<std::uint64_t>(player.getRuntimeID());
    ticket.aimCell = packBlockPos(target.cell);
    ticket.aimRuntimeId = target.block->mNetworkId;
    ticket.hasAim = true;
    ticket.ordinaryEasy = ordinaryEasy;
    ticket.inputEpoch = placementState().manualInputEpoch();
    ticket.expectedSelectedSlot = player.getSelectedItemSlot();
    ticket.proof = receipt;
    telemetry::swapPhases().begin(receipt.serial, receipt.issuedAt, receipt.sourceSlot, receipt.targetSlot);
    placementState().armInventoryResume(ticket);
}

bool sameResumeAim(
    detail::InventoryResumeTicket const& ticket, ProjectionTarget const& target
) {
    return ticket.hasAim && target.block
        && packBlockPos(target.cell) == ticket.aimCell
        && target.block->mNetworkId == ticket.aimRuntimeId;
}

// Re-read every live fact after the native packet handler returned. A received
// packet is not evidence; the matching receipt and the actual local slot image
// are. This never clears the receipt on a partial/short image so a later packet
// for the other slot can still complete the proof.
std::optional<detail::InventoryResumeTicket> confirmInventoryResume(
    Player& player, std::uint64_t now, std::uint64_t expectedSerial = 0
) {
    auto& state = placementState();
    auto const receipt = state.pendingInventorySwap();
    auto const ticket = state.inventoryResumeTicket();
    if (!receipt || !ticket || receipt->serial != ticket->serial
        || (expectedSerial && ticket->serial != expectedSerial)) {
        telemetry::count(telemetry::Event::ResumeSerialMismatch);
        state.clearInventoryResume();
        return std::nullopt;
    }
    if (!ticket->ordinaryEasy || !ticket->hasAim) {
        telemetry::count(telemetry::Event::InventoryResumeCanceled);
        state.clearInventoryResume();
        return std::nullopt;
    }
    if (now > ticket->expiresAt) {
        telemetry::count(telemetry::Event::ResumeExpired);
        telemetry::count(telemetry::Event::InventoryResumeCanceled);
        state.clearInventorySwap();
        return std::nullopt;
    }
    auto client = ll::service::getClientInstance();
    if (!client || client->getLocalPlayer() != &player
        || !client->isInGameInputEnabled() || structure::isGuiVisible()
        || static_cast<std::uint8_t>(state.placementMode()) != ticket->mode
        || player.getDimensionId() != ticket->dimension
        || static_cast<std::uint64_t>(player.getRuntimeID()) != ticket->playerRuntimeId
        || state.manualInputEpoch() != ticket->inputEpoch
        || player.getSelectedItemSlot() != ticket->expectedSelectedSlot
        || state.aimSelection().userOwned) {
        telemetry::swapPhases().reason(ticket->serial, telemetry::SwapReason::Owner);
        telemetry::count(telemetry::Event::ResumeOwnerChanged);
        telemetry::count(telemetry::Event::InventoryResumeCanceled);
        state.clearInventoryResume();
        return std::nullopt;
    }
    if (!exactResumeTarget(player, *receipt, now)) {
        telemetry::swapPhases().reason(ticket->serial, telemetry::SwapReason::Partial);
        telemetry::count(telemetry::Event::ResumePartialImage);
        return std::nullopt;
    }
    state.observeSwapDelay(*receipt,now);
    telemetry::count(telemetry::Event::InventoryResumeReady);
    telemetry::swapPhases().mark(ticket->serial, telemetry::SwapPhase::Ready, now);
    return *ticket;
}

// Which face of a cell points most along the given (unit) direction.
uchar faceToward(Vec3 const& v) {
    float const absX = std::abs(v.x);
    float const absY = std::abs(v.y);
    float const absZ = std::abs(v.z);
    if (absX >= absY && absX >= absZ) {
        return v.x > 0 ? static_cast<uchar>(Facing::Name::East) : static_cast<uchar>(Facing::Name::West);
    }
    if (absY >= absZ) {
        return v.y > 0 ? static_cast<uchar>(Facing::Name::Up) : static_cast<uchar>(Facing::Name::Down);
    }
    return v.z > 0 ? static_cast<uchar>(Facing::Name::South) : static_cast<uchar>(Facing::Name::North);
}

// Shared by easy-place and range placement: pick the placement target for a
// ghost `cell` given the approach direction (unit vector from the player
// toward the cell). Prefers a real, non-air neighbor as the support; when none
// exists it falls back to pointing mPos at the ghost cell itself (the server
// places at an air mPos).
ProjectionTarget selectPlacementTarget(BlockSource& region, BlockPos const& cell, Vec3 const& approachDir, Block const* block) {
    uchar bestFace = std::numeric_limits<uchar>::max();
    float bestScore = std::numeric_limits<float>::lowest();
    bool bestInteractive=true;
    for (uchar face = 0; face < 6; ++face) {
        BlockPos const at = neighborOf(cell, face);
        if (!block || !detail::isValidPlacementSupport(region, at, *block)) continue;
        float const offX = static_cast<float>(at.x - cell.x);
        float const offY = static_cast<float>(at.y - cell.y);
        float const offZ = static_cast<float>(at.z - cell.z);
        float const score = -(offX * approachDir.x + offY * approachDir.y + offZ * approachDir.z);
        bool const interactive=detail::isInteractivePlacementSupport(region.getBlock(at));
        if ((bestInteractive && !interactive)
            || (bestInteractive==interactive && score > bestScore)) {
            bestInteractive=interactive;
            bestScore = score;
            bestFace = face;
        }
    }
    if (bestFace == std::numeric_limits<uchar>::max()) {
        // No real support nearby. The server places the block AT an air mPos
        // (instead of mPos.neighbor(mFace) for a solid mPos), so point mPos at
        // the ghost cell itself to make the block land there.
        return ProjectionTarget{cell, cell, oppositeFace(faceToward({-approachDir.x, -approachDir.y, -approachDir.z})), block};
    }
    return ProjectionTarget{cell, neighborOf(cell, bestFace), oppositeFace(bestFace), block};
}

// Shared by the full placement predictor below. For a placed top cell, its
// non-connection states must still match before it can anchor a column.
bool manualSerializedPlacementMatches(Block const& predicted, Block const& ghost);
std::string serializedState(Block const& block, char const* key);

bool isDoubleSlab(Block const&);
bool singleForDouble(Block const&, Block const&);
bool slabPair(Block const&, Block const&, ItemStack const&);

// Only the exposed central face of the matching half can take a second slab.
int slabMergeFace(Block const& live, Block const& ghost) {
    if (!singleForDouble(live, ghost)) return -1;
    auto const half = serializedState(live, "minecraft:vertical_half");
    auto const old = serializedState(live, "top_slot_bit");
    if (half.empty() && old.empty()) return -1;
    if ((half.empty() || half == "bottom") && (old.empty() || old == "0")) return 1;
    if ((half.empty() || half == "top") && (old.empty() || old == "1")) return 0;
    return -1;
}

void markSubmittedPlacement(ProjectionTarget const& plan, std::uint64_t now) {
    std::optional<std::uint32_t> firstSlabTarget;
    if (plan.block && plan.at != plan.cell && isDoubleSlab(*plan.block))
        firstSlabTarget = static_cast<std::uint32_t>(plan.block->mNetworkId);
    placementState().recordRecentPlacement(packBlockPos(plan.cell),now,now+kCellLockMs,firstSlabTarget);
}

bool observeSlabMerge(BlockPos const& cell, Block const& live, Block const& ghost) {
    if (slabMergeFace(live,ghost) < 0) return false;
    placementState().observeMatchingSlabHalf(packBlockPos(cell),static_cast<std::uint32_t>(ghost.mNetworkId));
    return true;
}

int currentGlowLichenMask(Block const& live) {
    if(live.isAir())return 0;
    if(live.getTypeName()!="minecraft:glow_lichen")return -1;
    return detail::glowLichenMask(serializedState(live,"multi_face_direction_bits"));
}
bool canAddGlowLichenFace(Block const& live,Block const& ghost) {
    return ghost.getTypeName()=="minecraft:glow_lichen" &&
        detail::glowLichenNeedsFace(currentGlowLichenMask(live),
            detail::glowLichenMask(serializedState(ghost,"multi_face_direction_bits")));
}

// Voxel raycast (Amanatides & Woo) against the real world plus the projection's
// virtual grid. The vanilla crosshair hit result never sees LHolo's drawn ghost
// blocks, so the ray is traced manually: real blocks block it, projected
// missing cells are the placement targets.
bool placementPathVisible(
    BlockSource& region,
    Vec3 const& eye,
    Vec3 const& clickPos,
    BlockPos const& cell,
    BlockPos const& support
);

std::optional<ProjectionTarget> findProjectionTarget(
    LocalPlayer& player,
    Vec3 const&  origin,
    Vec3 const&  dir,
    float        maxDist,
    int          columnDepth = 1,
    bool         floorBandEnabled = false,
    std::vector<BlockPos> const* skippedCells = nullptr,
    bool         pickMode = false,
    bool         farRayEnabled = false
) {
    auto const rayOrigin = projection::detail::checkedVoxelRayOrigin(
        {origin.x, origin.y, origin.z}, {dir.x, dir.y, dir.z}, maxDist);
    if (!rayOrigin) return std::nullopt;
    auto& region = player.getDimensionBlockSource();

    BlockPos const eyeCell{(*rayOrigin)[0], (*rayOrigin)[1], (*rayOrigin)[2]};
    auto const excluded = [&](BlockPos const& cell) {
        return cell == eyeCell || (skippedCells && std::find(skippedCells->begin(),
            skippedCells->end(), cell) != skippedCells->end());
    };
    auto const visibleExpansion = [&](BlockPos const& cell) {
        Vec3 const center{cell.x + 0.5f, cell.y + 0.5f, cell.z + 0.5f};
        float const dx = center.x - origin.x, dy = center.y - origin.y, dz = center.z - origin.z;
        return dx*dx + dy*dy + dz*dz <= maxDist*maxDist
            && placementPathVisible(region, origin, center, cell, cell);
    };

    // A horizontal floor has projected neighbors on BOTH X and Z. A vertical
    // 4x4 wall has only one horizontal axis; aiming at its upper face must
    // keep the existing bottom-up wall path rather than turn into a floor.
    auto const isFloorAnchor = [&](BlockPos const& aim) {
        if (!projection::queryProjection(player, aim).block) return false;
        auto const hasAxis = [&](bool alongX) {
            int const value = alongX ? aim.x : aim.z;
            if (value < (std::numeric_limits<int>::max)()) {
                BlockPos const plus = alongX
                    ? BlockPos{value + 1, aim.y, aim.z}
                    : BlockPos{aim.x, aim.y, value + 1};
                if (projection::queryProjection(player, plus).block) return true;
            }
            if (value > (std::numeric_limits<int>::min)()) {
                BlockPos const minus = alongX
                    ? BlockPos{value - 1, aim.y, aim.z}
                    : BlockPos{aim.x, aim.y, value - 1};
                if (projection::queryProjection(player, minus).block) return true;
            }
            return false;
        };
        return hasAxis(true) && hasAxis(false);
    };

    // Only an explicitly aimed top face of a projected cell can open the
    // horizontal strip. Never scan arbitrary nearby rows, or change the Y
    // layer just because a player is standing at a different elevation.
    auto const selectFloorBand = [&](BlockPos const& aim) -> std::optional<ProjectionTarget> {
        auto const anchor = projection::queryProjection(player, aim);
        if (!anchor.block) return std::nullopt;
        detail::FloorBandCell const originCell{aim.x, aim.y, aim.z};
        // The aimed cell is offset zero. Each additional candidate advances
        // one cell along the horizontal viewing direction, never sideways.
        static std::optional<detail::FloorBandCell> lastLoggedAim;
        if (!lastLoggedAim || *lastLoggedAim != originCell) {
            lastLoggedAim = originCell;
            LHolo::getInstance().getSelf().getLogger().debug(
                "EasyPlace floor forward aim=({},{},{}) view=({},{}) offsets=[0,1,2,3]",
                aim.x, aim.y, aim.z, dir.x, dir.z
            );
        }
        for (int offset : detail::kFloorBandOffsets) {
            auto const pos = detail::floorBandCell(originCell, dir.x, dir.z, offset);
            if (!pos) continue;
            BlockPos const cell{pos->x, pos->y, pos->z};
            if (excluded(cell) || (farRayEnabled && offset && !visibleExpansion(cell))) continue;
            if (recentlyPlaced(cell, GetTickCount64()) || !region.getBlock(cell).isAir()) continue;
            auto const query = projection::queryPlacementProjection(player, cell);
            if (!query.block || !query.missing) continue;
            auto selected = selectPlacementTarget(region, cell, dir, query.block);
            selected.floorBand = true;
            if (offset) selected.rayAnchor = aim;
            return selected;
        }
        return std::nullopt;
    };

    // An aimed upper ghost (or an already built upper anchor) identifies ONE
    // X/Z column.  Unlike the previous top-first implementation, scan the
    // eligible 1..4 cells from BOTTOM TO TOP.  Never retarget other columns:
    // only the exact visible aimed cell can open this hidden-layer lookup.
    // Recently transmitted cells are pending, not server acknowledgements;
    // skip those to allow a bounded same-tick burst without duplicate sends.
    auto const selectColumnBottomUp = [&](BlockPos const& upper)
        -> std::optional<ProjectionTarget> {
        if (columnDepth <= 1) return std::nullopt;
        std::optional<ProjectionTarget> selected;
        int const chosenOffset = detail::firstEligibleBottomUpColumnOffset(columnDepth, [&](int offset) {
            if (upper.y < (std::numeric_limits<int>::min)() + offset) return false;
            BlockPos const cell{upper.x, upper.y - offset, upper.z};
            if (excluded(cell) || recentlyPlaced(cell, GetTickCount64())
                || !region.getBlock(cell).isAir()
                || (farRayEnabled && offset && !visibleExpansion(cell))) return false;
            auto const query = projection::queryEasyPlaceColumnCell(player, cell);
            if (!query.block || !query.missing) return false;
            selected = selectPlacementTarget(region, cell, dir, query.block);
            if (offset) selected->rayAnchor = upper;
            return true;
        });
        return chosenOffset >= 0 ? selected : std::nullopt;
    };

    auto const axisX = detail::voxelRayAxis(origin.x, (*rayOrigin)[0], dir.x);
    auto const axisY = detail::voxelRayAxis(origin.y, (*rayOrigin)[1], dir.y);
    auto const axisZ = detail::voxelRayAxis(origin.z, (*rayOrigin)[2], dir.z);
    int const stepX = axisX.step, stepY = axisY.step, stepZ = axisZ.step;
    auto const tDeltaX = axisX.delta, tDeltaY = axisY.delta, tDeltaZ = axisZ.delta;

    int x = (*rayOrigin)[0];
    int y = (*rayOrigin)[1];
    int z = (*rayOrigin)[2];
    BlockPos const originCell{x, y, z};
    auto tMaxX = axisX.nextBoundary, tMaxY = axisY.nextBoundary, tMaxZ = axisZ.nextBoundary;
    // Keep one explicit anchor even when all direct hits are pending or
    // rejected. An unrelated solid never opens a strip or hidden layer.
    std::optional<BlockPos> anchorCell;
    bool topFace = false;
    std::optional<BlockPos> farCell;
    Block const* farBlock = nullptr;
    bool const farRay = farRayEnabled && !pickMode;
    // A voxel occupied by a partial block need not intersect the crosshair.
    // Only pass it when the engine positively hits a farther tile on this ray.
    std::optional<float> liveHitDistance;

    for (int step = 0; step < 512; ++step) {
        double tEnter;
        uchar entryFace;
        if (tMaxX < tMaxY && tMaxX < tMaxZ) {
            x += stepX;
            tEnter = tMaxX;
            tMaxX += tDeltaX;
            entryFace = stepX > 0 ? static_cast<uchar>(Facing::Name::West) : static_cast<uchar>(Facing::Name::East);
        } else if (tMaxY < tMaxZ) {
            y += stepY;
            tEnter = tMaxY;
            tMaxY += tDeltaY;
            entryFace = stepY > 0 ? static_cast<uchar>(Facing::Name::Down) : static_cast<uchar>(Facing::Name::Up);
        } else {
            z += stepZ;
            tEnter = tMaxZ;
            tMaxZ += tDeltaZ;
            entryFace = stepZ > 0 ? static_cast<uchar>(Facing::Name::North) : static_cast<uchar>(Facing::Name::South);
        }
        if (tEnter > maxDist) break;

        BlockPos const cell{x, y, z};
        if (!region.getBlock(cell).isAir()) {
            if(!pickMode && !excluded(cell) && (region.getBlock(cell).getTypeName()=="minecraft:glow_lichen"
                || region.getBlock(cell).getBlockType().isSlabBlock())) {
                auto const ghost=projection::queryProjection(player,cell);
                if(ghost.block && (canAddGlowLichenFace(region.getBlock(cell),*ghost.block)
                    || observeSlabMerge(cell,region.getBlock(cell),*ghost.block))
                    && !recentlyPlaced(cell,GetTickCount64())) {
                    auto selected = selectPlacementTarget(region,cell,dir,ghost.block);
                    if (farRay) selected.rayAnchor = cell;
                    return selected;
                }
            }
            if (!pickMode && !farRay && placementState().placementMode() == PlacementMode::Easy) {
                auto const& live = region.getBlock(cell);
                auto const& name = live.getTypeName();
                if (live.getBlockType().isSlabBlock() || name.ends_with("_stairs")
                    || name.ends_with("_fence") || name == "minecraft:fence" || name.ends_with("_wall")) {
                    if (!liveHitDistance) {
                        liveHitDistance = 0.f;
                        auto const hit = player.traceRay(maxDist,true,true);
                        if (hit.mType == HitResultType::Tile && !hit.mIsHitLiquid && !hit.mIndirectHit
                            && hit.mBlock != cell) {
                            float const dx=hit.mPos.x-origin.x, dy=hit.mPos.y-origin.y, dz=hit.mPos.z-origin.z;
                            float const d=dx*dir.x+dy*dir.y+dz*dir.z;
                            if (d>0 && d<=maxDist && std::abs(dx-d*dir.x)<.002f
                                && std::abs(dy-d*dir.y)<.002f && std::abs(dz-d*dir.z)<.002f)
                                liveHitDistance = d;
                        }
                    }
                    if (*liveHitDistance > std::min({tMaxX,tMaxY,tMaxZ}) + .001) continue;
                }
            }
            if (farRay) {
                if (!anchorCell) {
                    auto const ghost = projection::queryProjection(player, cell);
                    if (ghost.block && ghost.block->mNetworkId == region.getBlock(cell).mNetworkId) {
                        anchorCell = cell;
                        topFace = entryFace == static_cast<uchar>(Facing::Name::Up);
                    }
                }
                break;
            }
            // A real block blocks the ray. Placing into the camera-side cell
            // (the vanilla placement position) fills an adjacent ghost. Never
            // target the cell the camera itself is standing in.
            BlockPos const neighbor = neighborOf(cell, entryFace);
            auto const query = projection::queryPlacementProjection(player, neighbor);
            if (pickMode) {
                // Creative pick: only the ghost face the crosshair actually
                // sees. No floor-band expansion, hidden column, recent-cell
                // suppression or support search may redirect the pick.
                if (neighbor != originCell && query.block && query.missing) {
                    Vec3 const center{
                        static_cast<float>(neighbor.x) + 0.5f,
                        static_cast<float>(neighbor.y) + 0.5f,
                        static_cast<float>(neighbor.z) + 0.5f};
                    return ProjectionTarget{
                        neighbor, cell, entryFace, query.block, center};
                }
                break;
            }
            if (neighbor != originCell && query.block && query.missing) {
                if (floorBandEnabled
                    && (entryFace == static_cast<uchar>(Facing::Name::Up) || dir.y < -0.2f)
                    && isFloorAnchor(neighbor))
                    return selectFloorBand(neighbor);
                if (auto lower = selectColumnBottomUp(neighbor)) return lower;
                if (!recentlyPlaced(neighbor, GetTickCount64()))
                    return ProjectionTarget{neighbor, cell, entryFace, query.block};
            }
            // A completed floor cell stays a valid strip anchor while adjacent
            // projected floor cells remain missing. Do not treat an unrelated
            // solid wall as a horizontal anchor.
            if (floorBandEnabled
                && (entryFace == static_cast<uchar>(Facing::Name::Up) || dir.y < -0.2f)
                && isFloorAnchor(cell)) {
                auto const anchor = projection::queryProjection(player, cell);
                if (anchor.block && anchor.block->mNetworkId == region.getBlock(cell).mNetworkId)
                    return selectFloorBand(cell);
            }
            // A completed upper layer may physically occlude the missing
            // blocks beneath it.  Only an exact matching projection block
            // may be used as a column anchor (not an arbitrary solid wall).
            if (columnDepth > 1) {
                auto const top = projection::queryProjection(player, cell);
                auto const& placedTop = region.getBlock(cell);
                if (top.block && (top.block->mNetworkId == placedTop.mNetworkId
                    || (detail::isVanillaConnectivityPlacementBlock(top.block->getTypeName())
                        && placedTop.getTypeName() == top.block->getTypeName()
                        && manualSerializedPlacementMatches(placedTop, *top.block)))) {
                    if (auto lower = selectColumnBottomUp(cell)) return lower;
                }
            }
            break;
        }
        auto const query = projection::queryPlacementProjection(player, cell);
        if (!query.block || !query.missing) continue;
        if (farRay) {
            anchorCell = cell;
            topFace = entryFace == static_cast<uchar>(Facing::Name::Up);
            if (!excluded(cell) && !recentlyPlaced(cell, GetTickCount64())) {
                farCell = cell;
                farBlock = query.block;
            }
            continue;
        }
        if (pickMode) {
            // The camera's own cell is never a pick target; the first visible
            // ghost beyond it is. No floor band or column scan is allowed.
            if (cell != originCell) {
                Vec3 const center{
                    static_cast<float>(cell.x) + 0.5f,
                    static_cast<float>(cell.y) + 0.5f,
                    static_cast<float>(cell.z) + 0.5f};
                return ProjectionTarget{
                    cell, cell, entryFace, query.block, center};
            }
            continue;
        }
        if (floorBandEnabled
            && (entryFace == static_cast<uchar>(Facing::Name::Up) || dir.y < -0.2f)
            && isFloorAnchor(cell))
            return selectFloorBand(cell);

        // An aimed upper ghost stays the anchor even after sending the lower
        // cells.  The next burst slot advances bottom-up instead of treating
        // the freshly sent top cell as the only reachable target.
        if (auto lower = selectColumnBottomUp(cell)) return lower;
        if (!recentlyPlaced(cell, GetTickCount64()))
            return selectPlacementTarget(region, cell, dir, query.block);
    }
    if (farCell && farBlock) {
        auto selected = selectPlacementTarget(region, *farCell, dir, farBlock);
        selected.rayAnchor = *farCell;
        selected.floorBand = floorBandEnabled && anchorCell == farCell && topFace && isFloorAnchor(*farCell);
        return selected;
    }
    if (anchorCell) {
        if (floorBandEnabled && topFace && isFloorAnchor(*anchorCell))
            return selectFloorBand(*anchorCell);
        return selectColumnBottomUp(*anchorCell);
    }
    return std::nullopt;
}

// Predeclared: fast opaque classification is defined below the send path.
bool isFastOpaquePlacementCandidate(Block const& block);
bool canNativeBurstPlace(ProjectionTarget const& target);

CompoundTag const* placementSerializedStates(Block const& block);
auto coverageStates(Block const& block) {
    auto const* states = placementSerializedStates(block);
    return states ? &states->mTags : nullptr;
}

bool coverageFullSupport(Block const& block) {
    return block.getBlockType().mIsOpaqueFullBlock;
}

// A portable trait: the fixture's item model has no mBlock member, while the
// real ItemStack does. The production check is "is this a block item"; the
// fixture deliberately supplies the block-item boundary and tests the rest.
template <class Stack>
bool stackHoldsBlockItem(Stack const& stack) {
    if constexpr (requires { stack.blockItem; }) return stack.blockItem;
    else if constexpr (requires { stack.mBlock; }) return stack.mBlock != nullptr;
    else return true;
}

template <class Stack>
Block const* stackBlock(Stack const& stack) {
    if constexpr (requires { stack.mBlock; }) return stack.mBlock;
    else return nullptr;
}

bool coverageGlass(std::string_view name) {
    if (!name.starts_with("minecraft:")) return false;
    name.remove_prefix(10);
    if (name == "glass" || name == "tinted_glass" || name == "stained_glass") return true;
    if (!name.ends_with("_stained_glass")) return false;
    name.remove_suffix(std::string_view("_stained_glass").size());
    for (auto color : {"white","orange","magenta","light_blue","yellow","lime","pink","gray",
                       "light_gray","cyan","purple","blue","brown","green","red","black"})
        if (name == color) return true;
    return false;
}

bool coverageConnection(std::string_view name) {
    return detail::isVanillaConnectivityPlacementBlock(name)
        && name != "minecraft:wall" && !name.ends_with("copper_bars");
}

bool coverageLegacy(std::string_view name) {
    return name == "minecraft:ladder" || name == "minecraft:torch";
}

bool coverageExpansion(std::string_view name) {
    return coverageGlass(name) || coverageConnection(name);
}

bool coverageMatches(Block const& ghost, Block const& actual) {
    if (ghost.getTypeName() != actual.getTypeName()) return false;
    auto const* expected = coverageStates(ghost);
    auto const* observed = coverageStates(actual);
    if (!expected || !observed) return false;
    if (detail::isVanillaLeaves(ghost.getTypeName()))
        return detail::manualPlacementStateMapsMatch(ghost.getTypeName(), *expected, *observed);
    if (ghost.mNetworkId == actual.mNetworkId) return *expected == *observed;
    // Different IDs need an identifiable derived difference. Never ignore
    // missing keys, unknown states or an unexplained permutation change.
    auto const name = ghost.getTypeName();
    if (!coverageConnection(name) || expected->size() != observed->size()) return false;
    bool derived = false;
    for (auto const& [key, value] : *expected) {
        auto const it = observed->find(key);
        if (it == observed->end()) return false;
        if (value == it->second) continue;
        if (!detail::isManualPlacementDerivedState(name, key)) return false;
        derived = true;
    }
    return derived;
}

// Only promote a plan predicted with the live block item. Run again after
// equipment delivery, with the same support-relative coordinates as use-on.
bool coveragePrediction(LocalPlayer& player, ProjectionTarget const& target, ItemStack const& live) {
    auto const* source = stackBlock(live);
    if (!source || live.isNull() || !target.block || (!target.itemSpecificPrediction && !coverageLegacy(target.block->getTypeName()))
        || target.orientationClass != detail::NativeOrientationClass::Stable
        || target.interactionRotation || target.requireNativeRotationSync
        || target.at == target.cell || !validFace(target.face)
        || neighborOf(target.at, target.face) != target.cell
        || source->getTypeName() != target.block->getTypeName()) return false;
    auto& region = player.getDimensionBlockSource();
    auto const& support = region.getBlock(target.at);
    if ((!coverageFullSupport(support) && !coverageGlass(support.getTypeName()))
        || !region.getExtraBlock(target.at).isAir() || !region.getExtraBlock(target.cell).isAir()
        || !region.getBlock(target.cell).isAir()
        || !detail::isValidPlacementSupport(region, target.at, *source)
        || detail::isInteractivePlacementSupport(support)) return false;
    Vec3 const hit{target.clickPos.x - target.at.x, target.clickPos.y - target.at.y,
                   target.clickPos.z - target.at.z};
    float const normal = target.face < 2 ? hit.y : target.face < 4 ? hit.z : hit.x;
    auto const eye = player.getEyePos();
    float const side = target.face < 2 ? eye.y-target.clickPos.y
        : target.face < 4 ? eye.z-target.clickPos.z : eye.x-target.clickPos.x;
    if ((target.face % 2 ? side <= 0 : side >= 0) || normal != (target.face % 2) || !(hit.x >= 0 && hit.x <= 1 && hit.y >= 0
        && hit.y <= 1 && hit.z >= 0 && hit.z <= 1)) return false;
    auto const& predicted = source->getBlockType().getPlacementBlock(
        player, target.cell, target.face, hit, live.getAuxValue());
    return coverageMatches(*target.block, predicted);
}

bool currentInputPlan(LocalPlayer& player, ProjectionTarget const& plan, ItemStack const& live) {
    if (!plan.block || !plan.itemSpecificPrediction || !plan.requireNativeRotationSync
        || !plan.interactionRotation || plan.at == plan.cell
        || plan.orientationClass != detail::NativeOrientationClass::Stable) return false;
    std::string_view const name = plan.block->getTypeName();
    if (!name.starts_with("minecraft:") || !(name.ends_with("_stairs")
        || detail::isTrapdoor(name) || name == "minecraft:fence_gate" || name.ends_with("_fence_gate"))) return false;
    auto const& look = player.getRotation();
    if (look.x != plan.interactionRotation->pitch || look.y != plan.interactionRotation->yaw)
        return false;
    auto const* source = stackBlock(live);
    if (!source || live.isNull() || source->getTypeName() != name) return false;
    Vec3 const hit{plan.clickPos.x-plan.at.x,plan.clickPos.y-plan.at.y,plan.clickPos.z-plan.at.z};
    if (!name.ends_with("fence_gate") && plan.face >= 2 && hit.y == .5f) return false;
    return coverageMatches(*plan.block, source->getBlockType().getPlacementBlock(
        player, plan.cell, plan.face, hit, live.getAuxValue()));
}

// One route decision for every assisted mode. It deliberately does not look at
// PlacementMode: Manual, Easy, EasyMulti and Range all use the same native
// build route when the target is a normal vanilla interaction on a real,
// visible support with the planned stack already selected. Otherwise the
// caller uses the explicit-use route; this function never authorizes a second
// action after a failed native call.
bool canNativeBuildBlock(
    LocalPlayer& player,
    ProjectionTarget const& target,
    int slot,
    ItemStack const& planned,
    bool selectionPlanned = false,
    detail::NativeBuildReject* rejection = nullptr,
    bool allowAnyPlannedBlock = false,
    bool allowStableOrientation = false
) {
    auto& region = player.getDimensionBlockSource();
    if (slot < 0 || slot >= kInventorySlots) {
        if (rejection) *rejection = detail::NativeBuildReject::MissingItem;
        return false;
    }
    auto const& live = player.getInventory().getItem(slot);
    auto const eye = player.getEyePos();
    auto const pickRange = player.getPickRange();

    detail::NativeBuildConditions conditions{};
    conditions.hasGameMode = player.mGameMode.get() != nullptr;
    conditions.validFace = validFace(target.face);
    conditions.cellIsAir = region.getBlock(target.cell).isAir();
    auto const* placing = stackBlock(live);
    if (!placing) placing = target.block;
    conditions.hasRealSupport = placing && target.at != target.cell
        && detail::isValidPlacementSupport(region, target.at, *placing);
    conditions.supportFaceMapsToCell = conditions.hasRealSupport
        && neighborOf(target.at, target.face) == target.cell;
    float const dx = target.clickPos.x - eye.x;
    float const dy = target.clickPos.y - eye.y;
    float const dz = target.clickPos.z - eye.z;
    conditions.withinReach = std::isfinite(dx) && std::isfinite(dy)
        && std::isfinite(dz) && std::isfinite(pickRange) && pickRange > 0.0f
        && dx * dx + dy * dy + dz * dz <= pickRange * pickRange;
    conditions.faceVisible = conditions.hasRealSupport
        && conditions.supportFaceMapsToCell
        && placementPathVisible(region, eye, target.clickPos,
            target.cell, target.at);
    conditions.itemPresent = !live.isNull() && swapCount(live) > 0;
    conditions.itemIsBlock = stackHoldsBlockItem(live);
    conditions.itemMatchesPlan = !planned.isNull()
        && live.getIdAux() == planned.getIdAux();
    conditions.slotSelected = selectionPlanned
        || player.getSelectedItemSlot() == slot;
    // buildBlock follows the vanilla interaction path: an interactive support
    // (chest, hopper, repeater, ...) may be used instead of placing against it.
    // The explicit-use route carries the intended placement click directly.
    conditions.supportIsInteractive = conditions.hasRealSupport
        && detail::isInteractivePlacementSupport(region.getBlock(target.at));
    conditions.rotationIndependent = !target.interactionRotation
        && !target.requireNativeRotationSync;
    bool const expanded = target.block && placementState().easyMultiMode()
        && coverageExpansion(target.block->getTypeName());
    conditions.supportedBlockState = target.block && (expanded
        ? coveragePrediction(player, target, live) : canNativeBurstPlace(target));
    if (allowStableOrientation
        && target.orientationClass == detail::NativeOrientationClass::Stable) {
        // QA-only immediate route: the current real rotation already
        // reproduced the projected state under the actual item predictor.
        conditions.rotationIndependent = true;
    }
    if (allowAnyPlannedBlock && target.block && conditions.hasRealSupport) {
        // A planned real-support interaction is supported by the native
        // buildBlock path in QA mode even when it is not one of the historical
        // opaque burst families. The exact hit/build context is supplied at
        // the call, and the planner has already matched the full state.
        conditions.supportedBlockState = true;
    }
    auto const reason = detail::nativeBuildRejection(conditions);
    if (rejection) *rejection = reason;
    return reason == detail::NativeBuildReject::None;
}

// Convert a validated plan into the portable request used by the native
// context boundary and by the QA rotation queue. No game pointer survives in
// the request; the executor revalidates every field against the live world.
detail::NativeBuildRequest makeNativeBuildRequest(
    LocalPlayer& player,
    ProjectionTarget const& target,
    int slot,
    ItemStack const& item
) {
    auto const& region = player.getDimensionBlockSource();
    auto const& state = placementState();
    detail::NativeBuildRequest request{};
    request.cellX = target.cell.x;
    request.cellY = target.cell.y;
    request.cellZ = target.cell.z;
    request.supportX = target.at.x;
    request.supportY = target.at.y;
    request.supportZ = target.at.z;
    request.clickX = target.clickPos.x;
    request.clickY = target.clickPos.y;
    request.clickZ = target.clickPos.z;
    request.face = target.face;
    request.slot = slot;
    request.itemId = item.getId();
    request.itemAux = item.getAuxValue();
    request.itemCount = swapCount(item);
    request.ghostRuntimeId = target.block ? target.block->mNetworkId : 0U;
    request.supportNetworkId = region.getBlock(target.at).mNetworkId;
    request.cellKey = static_cast<std::uint64_t>(packBlockPos(target.cell));
    request.inputEpoch = state.manualInputEpoch();
    request.ownerEpoch = state.manualInputEpoch();
    request.requestedAt = GetTickCount64();
    request.inventorySwapSerial = tSwapTraceSerial;
    request.expiresAt = request.requestedAt + 500;
    request.dimension = static_cast<int>(player.getDimensionId());
    request.rotationRequired = target.requireNativeRotationSync
        || target.interactionRotation.has_value();
    if (target.interactionRotation) {
        request.pitch = target.interactionRotation->pitch;
        request.yaw = target.interactionRotation->yaw;
    } else {
        auto const& rotation = player.getRotation();
        request.pitch = rotation.x;
        request.yaw = rotation.y;
    }
    request.orientation = target.orientationClass;
    request.route = detail::qaRotationRoute();
    if (request.route == detail::NativeRotationRoute::Stable
        && target.orientationClass != detail::NativeOrientationClass::Stable) {
        // Stable is never silently promoted to an unproven immediate action.
        request.route = detail::NativeRotationRoute::FixedTwoPrime;
    }
    request.mode = static_cast<std::uint8_t>(state.placementMode());
    return request;
}

bool nativeBuildSucceeded(detail::NativeBuildResult const& result) noexcept {
    return result.submitted || result.sendObserved || result.localApplied;
}


// BDS item-use lifecycle staging. Vanilla 1.26.51 captures pair a
// StartItemUseOn action with ItemUse and send StopItemUseOn ~150ms later.
// The older direct inventory transaction remains the default for 1/tick.
// Only the explicitly experimental multi-send Easy Place path uses this.
// Running exclusively on the local player's game tick avoids new hooks/threads.
struct PendingBdsItemUseStop {
    BlockPos target;
    ActorRuntimeID runtimeId;
    LocalPlayer* player;
    Level* level;
    int dimension;
    std::uint64_t sessionEpoch;
    std::uint64_t stopAt;
};
std::vector<PendingBdsItemUseStop> gPendingBdsStops;
constexpr std::uint64_t kBdsItemUseStopDelayMs = 150;
void sendBdsUseAction(PacketSender& sender, ActorRuntimeID id,
                      PlayerActionType action, BlockPos const& pos,
                      BlockPos const& resultPos, int face) {
    PlayerActionPacket packet;
    packet.mRuntimeId.get() = id;
    packet.mAction = action;
    packet.mPos.get() = pos;
    packet.mResultPos.get() = resultPos;
    packet.mFace = face;
    packet.mIsFromServerPlayerMovementSystem = false;
    sender.sendToServer(packet);
}
void flushPendingBdsUseStops(LocalPlayer& player, PacketSender& sender) {
    auto const now = GetTickCount64();
    auto const id = player.getRuntimeID();
    for (auto it = gPendingBdsStops.begin(); it != gPendingBdsStops.end();) {
        // Never send an old world's stop action to the new world/session.
        if (it->player != &player || it->level != &player.getLevel()
            || it->runtimeId != id
            || it->dimension != static_cast<int>(player.getDimensionId())
            || it->sessionEpoch != placementState().placementSessionEpoch()) {
            it = gPendingBdsStops.erase(it);
        } else if (now >= it->stopAt) {
            sendBdsUseAction(sender,id,PlayerActionType::StopItemUseOn,
                it->target,BlockPos{0,0,0},0);
            it = gPendingBdsStops.erase(it);
        } else ++it;
    }
}

bool claimOrdinaryPlacementAction(LocalPlayer& player) {
    auto& state = placementState();
    // Explicit EasyMulti alone can burst; all other modes admit at most one
    // native/legacy action per simulation tick, including event continuations.
    if (state.easyMultiMode()) return true;
    if (state.claimOrdinaryPlacementTick(
            static_cast<std::uint64_t>(player.getLevel().getCurrentTick().tickID))) return true;
    telemetry::swapPhases().reason(tSwapTraceSerial, telemetry::SwapReason::TickBudget);
    telemetry::count(telemetry::Event::PlacementTickBudget);
    return false;
}

detail::PlacementDispatchResult placeBlock(LocalPlayer& player, ProjectionTarget const& target, int slot, ItemStack const& item,
    std::optional<bool> plannedNative = {}, bool* verifiedPlace = nullptr) {
    // Recheck at the final dispatch boundary too. A multi-placement tick must
    // not emit its remaining EasyMulti actions after physical RMB release.
    auto& state = placementState();
    if (state.easyMultiPlacementActive()) {
        bool const down = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        state.observeEasyMultiPhysicalInput(down);
        if (!state.easyMultiInputActive(down)) {
            telemetry::count(telemetry::Event::DispatchRejected);
            return detail::PlacementDispatchResult::Rejected;
        }
    }
    // Never serialize an out-of-range face. Facing's lookup tables are fixed
    // six-entry arrays and an invalid face would be both an OOB read locally
    // and malformed placement data on the wire.
    if (fast::locked(slot) || !validFace(target.face)) {
        telemetry::count(telemetry::Event::DispatchRejected);
        return detail::PlacementDispatchResult::Rejected;
    }
    auto& region = player.getDimensionBlockSource();
    auto const& destination = region.getBlock(target.cell);
    bool const doubleSlab = target.block && isDoubleSlab(*target.block);
    bool const merging = doubleSlab && target.at == target.cell;
    if (doubleSlab) {
        auto const* single = stackBlock(item);
        if (!single || !slabPair(*single,*target.block,item) || !region.getExtraBlock(target.cell).isAir())
            return detail::PlacementDispatchResult::Rejected;
        if (merging && (slabMergeFace(destination,*target.block) != target.face
            || !slabPair(destination,*target.block,item)
            || target.clickPos.y != target.cell.y + .5f))
            return detail::PlacementDispatchResult::Rejected;
    }
    if (!destination.isAir() && !merging
        && (!target.block || !canAddGlowLichenFace(region.getBlock(target.cell),*target.block)))
        return detail::PlacementDispatchResult::Rejected;
    auto const* placing = stackBlock(item);
    if (!placing) placing = target.block;
    if (!placing || (!merging && !detail::placementSupportStillValid(
            region, target.at, target.face, target.cell, *placing)))
        return detail::PlacementDispatchResult::Rejected;
    if (target.block) {
        auto const required=detail::supportOrientation(*target.block,serializedState);
        if(required.kind!=detail::SupportOrientation::Free) {
            auto const& support=region.getBlock(target.at);
            if(support.isAir() || !required.accepts(target.face,
                neighborOf(target.at,target.face)==target.cell,detail::supportOrientation(support,serializedState)))
                return detail::PlacementDispatchResult::Rejected;
        }
    }
    if(target.block && target.block->getTypeName()=="minecraft:glow_lichen") {
        auto const current=currentGlowLichenMask(region.getBlock(target.cell));
        auto const expected=detail::glowLichenMask(serializedState(*target.block,"multi_face_direction_bits"));
        auto const bit=detail::glowLichenSupportBit(oppositeFace(target.face));
        if(!detail::glowLichenNeedsFace(current,expected) || target.at==target.cell
            || neighborOf(target.at,target.face)!=target.cell
            || !(expected&bit) || (current&bit))
            return detail::PlacementDispatchResult::Rejected;
    }

    // One native dispatch engine for Manual, ordinary Easy, EasyMulti and
    // Range. In the normal build the route is a property of the target and the
    // real selected stack: a normal vanilla interaction against a real,
    // visible support is handed to GameMode::buildBlock. The explicit-use
    // transaction remains a deterministic route for targets that need an exact
    // click point, an air mPos or a proven event rotation. It is never a
    // fallback after a native attempt.
    //
    // The QA-native build has a stricter contract: every assisted mode uses
    // this same engine for every supported target, directional targets go
    // through a genuine-input rotation queue, and any unsupported/unproven
    // target fails closed with a logged reason instead of silently using the
    // legacy ItemUse comparator.
    bool const qaNative = detail::qaNativeOnly();
    bool const qaLegacy = detail::qaLegacyComparator();
    if (!qaLegacy) {
        bool const stableOrientation =
            target.orientationClass == detail::NativeOrientationClass::Stable;
        bool const stableQaRoute =
            detail::qaRotationRoute() == detail::NativeRotationRoute::Stable;
        bool const rotationRequired = target.requireNativeRotationSync
            || target.interactionRotation.has_value();
        bool const immediateNative = !rotationRequired
            || (qaNative && stableQaRoute && stableOrientation);
        if (immediateNative) {
            detail::NativeBuildReject nativeRejection{};
            bool const nativeBuild = canNativeBuildBlock(
                player, target, slot, item, /*selectionPlanned=*/false,
                &nativeRejection, /*allowAnyPlannedBlock=*/qaNative,
                /*allowStableOrientation=*/qaNative && stableOrientation);
            if (plannedNative && *plannedNative != nativeBuild)
                return detail::PlacementDispatchResult::Rejected;
            if (nativeBuild) {
                auto const request = makeNativeBuildRequest(player, target, slot, item);
                if (!claimOrdinaryPlacementAction(player))
                    return detail::PlacementDispatchResult::Rejected;
                telemetry::count(telemetry::Event::NativeAttempt);
                telemetry::swapPhases().mark(request.inventorySwapSerial, telemetry::SwapPhase::NativeAttempt, GetTickCount64());
                detail::NativeBuildResult result{};
                auto const invoked = app::invokeNativeCallback([&] {
                    result = detail::nativeBuildWithContext(player, request, false);
                }, [](char const* reason) noexcept {
                    app::reportNativeCallbackFailure("native buildBlock", reason);
                });
                if (!invoked) {
                    // GameMode or the sender can throw after the Place packet
                    // was emitted. No result means uncertainty, not proof of
                    // a no-send; lock only this cell against an immediate replay.
                    markPlaced(target.cell,GetTickCount64());
                    return detail::PlacementDispatchResult::Rejected;
                }
                if (verifiedPlace) *verifiedPlace = result.verifiedPlace;
                telemetry::recordNativeSwapResult(request.inventorySwapSerial, result.submitted,
                    result.localApplied, result.sendObserved, GetTickCount64());
                telemetry::count(result.submitted
                    ? telemetry::Event::NativeReturnedTrue
                    : telemetry::Event::NativeReturnedFalse);
                if (result.sendObserved) {
                    telemetry::count(telemetry::Event::NativeSendObserved);
                    telemetry::swapPhases().mark(tSwapTraceSerial, telemetry::SwapPhase::Send, GetTickCount64());
                    if (tEventResumeActive)
                        telemetry::count(telemetry::Event::ResumeNativeSendObserved);
                }
                if (result.localApplied && !result.submitted)
                    telemetry::count(telemetry::Event::NativeLocalConfirm);
                // A sender observation with neither native success nor local
                // application is uncertain: reserve its cell, but never use
                // it as progress for another action in this burst.
                if (placementState().easyMultiMode() && result.sendObserved
                    && !result.submitted && !result.localApplied) {
                    markPlaced(target.cell, GetTickCount64());
                    return detail::PlacementDispatchResult::Rejected;
                }
                if (!nativeBuildSucceeded(result)) {
                    telemetry::count(telemetry::Event::NativeRejected);
                    if (qaNative)
                        LHolo::getInstance().getSelf().getLogger().info(
                            "NATIVE_QA_REJECT cell=({},{},{}) mode={} reason=native-no-send",
                            target.cell.x, target.cell.y, target.cell.z,
                            static_cast<int>(placementState().placementMode()));
                    return detail::PlacementDispatchResult::Rejected;
                }
                return result.submitted && result.sendObserved && result.localApplied
                    ? detail::PlacementDispatchResult::NativeApplied
                    : detail::PlacementDispatchResult::Sent; // Neither is a BDS acknowledgment
            }
            if (nativeRejection == detail::NativeBuildReject::NoGameMode) {
                telemetry::count(telemetry::Event::NativeNoGameMode);
                return detail::PlacementDispatchResult::Rejected;
            }
            if (qaNative) {
                telemetry::count(telemetry::Event::NativeRejected);
                LHolo::getInstance().getSelf().getLogger().info(
                    "NATIVE_QA_FAIL_CLOSED cell=({},{},{}) support=({},{},{}) face={} "
                    "orientation={} reason={} mode={}",
                    target.cell.x, target.cell.y, target.cell.z,
                    target.at.x, target.at.y, target.at.z,
                    static_cast<int>(target.face),
                    detail::nativeOrientationClassName(target.orientationClass),
                    detail::nativeBuildRejectReason(nativeRejection),
                    static_cast<int>(placementState().placementMode()));
                return detail::PlacementDispatchResult::Rejected;
            }
        } else if (qaNative) {
            bool const validRotationPlan = target.block
                && target.at != target.cell
                && detail::isValidPlacementSupport(region, target.at, *placing)
                // Queued native buildBlock can invoke an interactive support;
                // genuine sneaking equivalence has not been established.
                && !detail::isInteractivePlacementSupport(region.getBlock(target.at))
                && target.orientationClass != detail::NativeOrientationClass::Unknown
                && target.orientationClass != detail::NativeOrientationClass::NoLegalCandidate
                && target.orientationClass != detail::NativeOrientationClass::MissingPredictor;
            if (!validRotationPlan) {
                telemetry::count(telemetry::Event::NativeRejected);
                LHolo::getInstance().getSelf().getLogger().info(
                    "NATIVE_QA_FAIL_CLOSED cell=({},{},{}) orientation={} "
                    "reason=no-rotation-plan mode={}",
                    target.cell.x, target.cell.y, target.cell.z,
                    detail::nativeOrientationClassName(target.orientationClass),
                    static_cast<int>(placementState().placementMode()));
                return detail::PlacementDispatchResult::Rejected;
            }
            auto const request = makeNativeBuildRequest(player, target, slot, item);
            if (!detail::queueNativeBuild(request)) {
                telemetry::count(telemetry::Event::NativeRejected);
                LHolo::getInstance().getSelf().getLogger().info(
                    "NATIVE_QA_FAIL_CLOSED cell=({},{},{}) orientation={} "
                    "reason=rotation-queue-busy mode={}",
                    target.cell.x, target.cell.y, target.cell.z,
                    detail::nativeOrientationClassName(target.orientationClass),
                    static_cast<int>(placementState().placementMode()));
                return detail::PlacementDispatchResult::Rejected;
            }
            telemetry::count(telemetry::Event::NativeQueued);
            return detail::PlacementDispatchResult::Queued;
        }
    }
    if (qaNative && !qaLegacy) {
        // Defensive: the QA-native route must never fall through to the legacy
        // comparator. Reaching here means the target was not proven native.
        telemetry::count(telemetry::Event::NativeRejected);
        return detail::PlacementDispatchResult::Rejected;
    }

    // Server-authoritative placement: build an ItemUseInventoryTransaction and
    // deliver it through the client's packet sender (LoopbackPacketSender in
    // single-player, the network sender on a real server). GameMode::useItemOn
    // only predicts locally and Player::sendNetworkPacket does not reach the
    // integrated server, so neither persists.
    auto transactionBase = ComplexInventoryTransaction::fromType(
        ComplexInventoryTransaction::Type::ItemUseTransaction, InventoryTransaction{}
    );
    if (!transactionBase) return detail::PlacementDispatchResult::Rejected;
    auto& transaction = static_cast<ItemUseInventoryTransaction&>(*transactionBase);
    transaction.mType = ComplexInventoryTransaction::Type::ItemUseTransaction;
    transaction.mActionType = ItemUseInventoryTransaction::ActionType::Place;
    transaction.mTriggerType = ItemUseInventoryTransaction::TriggerType::PlayerInput;
    // mPos is the block that was clicked on; the server places the new block
    // at mPos.neighbor(mFace). Setting it to the support block makes the
    // placement land exactly on the target ghost cell.
    transaction.mPos = target.at;
    transaction.mFace = target.face;
    // The item is always in the selected hotbar slot by the time we place:
    // hotbar items are selected directly, backpack items were swapped in.
    transaction.mSlot = slot;
    transaction.mHand = HandSlot::Mainhand;
    transaction.mFromPos = player.getPosition();
    // ItemUseInventoryTransaction serializes the hit location relative to the
    // clicked block (mPos), while the planner stores an absolute world point for
    // reach checks. Sending the absolute coordinate made the server resolve the
    // stair half differently at some world heights.
    transaction.mClickPos = Vec3{
        target.clickPos.x - static_cast<float>(target.at.x),
        target.clickPos.y - static_cast<float>(target.at.y),
        target.clickPos.z - static_cast<float>(target.at.z),
    };
    transaction.mClientPredictedResult = ItemUseInventoryTransaction::PredictedResult::Success;
    transaction.mClientCooldownState = ItemUseInventoryTransaction::ClientCooldownState::Off;
    transaction.mTargetBlockId = region.getBlock(target.at).mNetworkId;
    transaction.setSelectedItem(item);
    // The server's stack-net-id system expects the item descriptor to carry
    // the stack net id. With the flag off the writer omits the net id bytes,
    // the server misaligns the stream while reading and silently drops the
    // packet before the transaction is ever validated.
    transaction.mItem.get().mIncludeNetIds = true;

    bool const requiresSneak = target.at != target.cell
        && detail::isInteractivePlacementSupport(region.getBlock(target.at));
    if (target.interactionRotation || requiresSneak) {
        auto const& current = player.getRotation();
        auto const angles = target.interactionRotation.value_or(
            detail::PlacementInteractionAngles{current.x,current.y});
        // Queue admission is NOT a server acknowledgement. Preserve that
        // distinction so range mode cannot send a different legacy item
        // transaction and invalidate the pending native AuthInput.
        if (detail::queueRotationPlacement(
                player,target.cell,packBlockPos(target.cell),
                target.block->mNetworkId,slot,item,angles.pitch,angles.yaw,
                std::move(transactionBase),target.requireNativeRotationSync,
                target.block->getTypeName().ends_with("_stairs"),tSwapTraceSerial,requiresSneak,
                target.interactionRotation.has_value(), target.door ? &*target.door : nullptr)) {
            telemetry::count(telemetry::Event::NativeQueued);
            if(target.requireNativeRotationSync)
                telemetry::count(telemetry::Event::StairQueued);
            return detail::PlacementDispatchResult::Queued;
        }
        return detail::PlacementDispatchResult::Rejected;
    }

    InventoryTransactionPacket packet(
        InventoryTransactionPacketPayload(std::move(transactionBase), true)
    );
    auto client = ll::service::getClientInstance();
    if (!client) return detail::PlacementDispatchResult::Rejected;
    auto& sender = client->getPacketSender();
    if (!claimOrdinaryPlacementAction(player))
        return detail::PlacementDispatchResult::Rejected;
    // Only the experimental 2..4/tick path changes the wire protocol.
    // A true vanilla start/use/stop action is more likely to be recognized by
    // BDS than extra independent ItemUse packets with no use lifecycle.
    bool const bdsLifecycle = placementState().easyMultiMode()
        && !placementState().manualMode() && !placementState().rangeEnabled()
        && placementState().easyPlaceMaxPerTick() > 1
        && (isFastOpaquePlacementCandidate(*target.block)
            || detail::isVanillaConnectivityPlacementBlock(target.block->getTypeName()));
    if (bdsLifecycle) {
        auto const id = player.getRuntimeID();
        auto const sessionEpoch = placementState().placementSessionEpoch();
        // Reserve first so allocation cannot fail after Start reaches BDS.
        if (gPendingBdsStops.size() >= 32) return detail::PlacementDispatchResult::Rejected;
        gPendingBdsStops.reserve((std::max)(gPendingBdsStops.capacity(), std::size_t{32}));
        // The sender can throw after an action crossed the transport. Reserve
        // this cell before the first wire call so an uncertain use is not
        // replayed on the next tick. Other cells remain immediately eligible.
        markPlaced(target.cell,GetTickCount64());
        sendBdsUseAction(sender,id,PlayerActionType::StartItemUseOn,
            target.at,target.cell,static_cast<int>(target.face));
        // Keep the matching Stop even if forwarding the transaction raises.
        gPendingBdsStops.push_back({target.cell,id,&player,&player.getLevel(),
            static_cast<int>(player.getDimensionId()),
            sessionEpoch, GetTickCount64()+kBdsItemUseStopDelayMs});
    } else {
        // A failed/throwing forward is ambiguous, not proof that nothing was
        // serialized. Lock this one cell before entering the send boundary.
        markPlaced(target.cell,GetTickCount64());
    }
    sender.sendToServer(packet);
    telemetry::swapPhases().mark(tSwapTraceSerial, telemetry::SwapPhase::Send, GetTickCount64());
    telemetry::count(telemetry::Event::PacketSent);
    return detail::PlacementDispatchResult::Sent;
}

// Candidate click points on the face of `cell` shared with the support in
// direction `sf`. Side faces get a low and a high point so the search can reach
// both halves (top/bottom slabs, upside-down stairs); top/bottom faces have a
// single natural point.
template <class F>
void forEachClickCandidate(BlockPos const& cell, uchar sf, F&& fn) {
    float const cx = static_cast<float>(cell.x);
    float const cy = static_cast<float>(cell.y);
    float const cz = static_cast<float>(cell.z);
    switch (static_cast<Facing::Name>(sf)) {
    case Facing::Name::Down:  fn(Vec3{cx + 0.5f, cy + 0.0f, cz + 0.5f}); break;
    case Facing::Name::Up:    fn(Vec3{cx + 0.5f, cy + 1.0f, cz + 0.5f}); break;
    case Facing::Name::North: fn(Vec3{cx + 0.5f, cy + 0.25f, cz + 0.0f});
                              fn(Vec3{cx + 0.5f, cy + 0.50f, cz + 0.0f});
                              fn(Vec3{cx + 0.5f, cy + 0.75f, cz + 0.0f}); break;
    case Facing::Name::South: fn(Vec3{cx + 0.5f, cy + 0.25f, cz + 1.0f});
                              fn(Vec3{cx + 0.5f, cy + 0.50f, cz + 1.0f});
                              fn(Vec3{cx + 0.5f, cy + 0.75f, cz + 1.0f}); break;
    case Facing::Name::West:  fn(Vec3{cx + 0.0f, cy + 0.25f, cz + 0.5f});
                              fn(Vec3{cx + 0.0f, cy + 0.50f, cz + 0.5f});
                              fn(Vec3{cx + 0.0f, cy + 0.75f, cz + 0.5f}); break;
    case Facing::Name::East:  fn(Vec3{cx + 1.0f, cy + 0.25f, cz + 0.5f});
                              fn(Vec3{cx + 1.0f, cy + 0.50f, cz + 0.5f});
                              fn(Vec3{cx + 1.0f, cy + 0.75f, cz + 0.5f}); break;
    default: break;
    }
}

// Ask vanilla getPlacementBlock what block WOULD result from each reachable
// support/click point using the player's real current rotation. Placements that
// need another facing are left for the player to aim correctly; no movement or
// input packet is altered.
bool isWithinPlacementReach(PlacementContext const& context, Vec3 const& clickPos) {
    float const dx = clickPos.x - context.eye.x;
    float const dy = clickPos.y - context.eye.y;
    float const dz = clickPos.z - context.eye.z;
    return dx * dx + dy * dy + dz * dz <= context.reachSquared;
}

// The explicit high-speed mode may inspect floor/column candidates that the
// ordinary crosshair ray never visited. Before the native predictor is asked,
// walk the actual voxels from the eye to the click point and reject a target
// whose face is hidden behind an unrelated solid block. The target cell and
// the clicked support are the only non-air cells the path may pass through.
// Ordinary Easy Place keeps its visible-ray path unchanged.
bool placementPathVisible(
    BlockSource& region,
    Vec3 const& eye,
    Vec3 const& clickPos,
    BlockPos const& cell,
    BlockPos const& support
) {
    float const dx = clickPos.x - eye.x;
    float const dy = clickPos.y - eye.y;
    float const dz = clickPos.z - eye.z;
    float const distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(distance > 0.0001f)) return true;
    Vec3 const dir{dx / distance, dy / distance, dz / distance};
    auto const origin = projection::detail::checkedVoxelRayOrigin(
        {eye.x, eye.y, eye.z}, {dir.x, dir.y, dir.z}, distance);
    if (!origin) return false;
    auto const axisX = detail::voxelRayAxis(eye.x, (*origin)[0], dir.x);
    auto const axisY = detail::voxelRayAxis(eye.y, (*origin)[1], dir.y);
    auto const axisZ = detail::voxelRayAxis(eye.z, (*origin)[2], dir.z);
    int x = (*origin)[0];
    int y = (*origin)[1];
    int z = (*origin)[2];
    double tMaxX = axisX.nextBoundary;
    double tMaxY = axisY.nextBoundary;
    double tMaxZ = axisZ.nextBoundary;
    for (int step = 0; step < 128; ++step) {
        double tEnter;
        if (tMaxX < tMaxY && tMaxX < tMaxZ) {
            x += axisX.step;
            tEnter = tMaxX;
            tMaxX += axisX.delta;
        } else if (tMaxY < tMaxZ) {
            y += axisY.step;
            tEnter = tMaxY;
            tMaxY += axisY.delta;
        } else {
            z += axisZ.step;
            tEnter = tMaxZ;
            tMaxZ += axisZ.delta;
        }
        if (tEnter > static_cast<double>(distance) + 0.0001) return true;
        BlockPos const visited{x, y, z};
        if (visited == cell || visited == support) continue;
        if (!region.getBlock(visited).isAir()) return false;
    }
    return false;
}

// Read a serialized Bedrock block-state value using the official Block API.
// Empty means the state is absent (all relevant numeric/string values below are
// non-empty, including zero as "0").
std::string serializedState(Block const& block, char const* key) {
    for (auto const& [rootKey, rootValue] : block.mSerializationId.get()) {
        if (rootKey != "states") continue;
        if (!rootValue.hold<::CompoundTag>()) break;
        for (auto const& [stateKey, stateValue] : rootValue.get<::CompoundTag>()) {
            if (stateKey != key) continue;
            auto const type = stateValue.getId();
            if (type == ::Tag::Type::Byte)
                return std::to_string(static_cast<int>(stateValue.get<::ByteTag>().data));
            if (type == ::Tag::Type::Int)
                return std::to_string(stateValue.get<::IntTag>().data);
            if (type == ::Tag::Type::String)
                return static_cast<std::string const&>(stateValue.get<::StringTag>());
            return {};
        }
        break;
    }
    return {};
}

bool sameSerializedState(Block const& predicted, Block const& ghost, char const* key) {
    std::string const expected = serializedState(ghost, key);
    return !expected.empty() && serializedState(predicted, key) == expected;
}

CompoundTag const* placementSerializedStates(Block const& block) {
    for (auto const& [key, value] : block.mSerializationId.get()) {
        if (key == "states" && value.hold<CompoundTag>()) return &value.get<CompoundTag>();
    }
    return nullptr;
}

bool sameFirstPresentSerializedState(
    Block const& predicted,
    Block const& ghost,
    char const* primary,
    char const* fallback
) {
    std::string const expectedPrimary = serializedState(ghost, primary);
    if (!expectedPrimary.empty()) return serializedState(predicted, primary) == expectedPrimary;
    std::string const expectedFallback = serializedState(ghost, fallback);
    return !expectedFallback.empty() && serializedState(predicted, fallback) == expectedFallback;
}

bool placementDirectionMatches(Block const& predicted, Block const& ghost) {
    return detail::placementDirectionStatesMatch(
        detail::placementDirectionRule(ghost.getTypeName()),
        [&](char const* key) { return serializedState(predicted, key); },
        [&](char const* key) { return serializedState(ghost, key); }
    );
}

std::optional<uchar> deterministicSupportDirection(Block const& ghost) {
    static_assert(static_cast<uchar>(Facing::Name::Down) == 0
        && static_cast<uchar>(Facing::Name::North) == 2
        && static_cast<uchar>(Facing::Name::South) == 3
        && static_cast<uchar>(Facing::Name::West) == 4
        && static_cast<uchar>(Facing::Name::East) == 5);
    auto facing = serializedState(ghost, "facing_direction");
    if (facing.empty()) facing = serializedState(ghost, "minecraft:facing_direction");
    return detail::deterministicSupportFace(ghost.getTypeName(), facing,
        serializedState(ghost, "torch_facing_direction"));
}
bool isFastOpaquePlacementCandidate(Block const& ghost) {
    if (!ghost.getBlockType().mIsOpaqueFullBlock
        || detail::placementDirectionRule(ghost.getTypeName())
            != detail::PlacementDirectionRule::None) {
        return false;
    }
    auto const* states = placementSerializedStates(ghost);
    if (!states) {
        // A full opaque cube with no serialized state set cannot be proven to
        // have no placement-controlled state, so it stays on the strict path.
        // Counted so a live log can distinguish "no states" from "has states".
        telemetry::count(telemetry::Event::CandidateStatesMissing);
        return false;
    }
    for (auto const& [key, value] : states->mTags) {
        (void)value;
        if (detail::isPlacementControlledStateKey(key)) return false;
    }
    return true;
}

// Admit only a fresh exact-predicted stable slab or pillar in addition to
// the established opaque-cube path. The native route still requires a real
// visible noninteractive support, selected stack, reach and an air target;
// rotation-dependent placements remain owned by genuine AuthInput.
bool isDoubleSlab(Block const& block);
bool canNativeBurstPlace(ProjectionTarget const& target) {
    if (!target.block) return false;
    if(target.block->getTypeName()=="minecraft:glow_lichen")return false;
    if (isFastOpaquePlacementCandidate(*target.block)) return true;
    if (target.orientationClass == detail::NativeOrientationClass::Stable
        && !target.interactionRotation && !target.requireNativeRotationSync
        && target.at != target.cell) {
        if (target.block->getBlockType().isSlabBlock()
            && !isDoubleSlab(*target.block)) return true;
        if (target.block->getBlockType().mIsOpaqueFullBlock
            && !serializedState(*target.block, "pillar_axis").empty()) return true;
    }
    if (!target.floorBand || !target.block->getBlockType().mIsOpaqueFullBlock
        || target.interactionRotation || target.requireNativeRotationSync) return false;
    // The support must be the exact block directly beneath the target.
    bool const below = target.at.x == target.cell.x
        && target.at.z == target.cell.z
        && static_cast<std::int64_t>(target.at.y) + 1 == target.cell.y;
    return detail::floorNativeVerticalDeepslate(
        target.block->getTypeName(),
        serializedState(*target.block, "pillar_axis"),
        static_cast<int>(target.face), below
    );
}

bool manualSerializedPlacementMatches(Block const& predicted, Block const& ghost) {
    // Identity is checked by the caller before this function. Do not treat
    // missing/malformed serialization as permission to ignore a runtime ID.
    auto const* expected = placementSerializedStates(ghost);
    auto const* actual = placementSerializedStates(predicted);
    return expected && actual && detail::manualPlacementStateMapsMatch(
        ghost.getTypeName(), expected->mTags, actual->mTags
    );
}

bool isTwoBlockDoor(Block const& block) {
    return block.hasProperty(BlockProperty::Door)
        && !serializedState(block, "upper_block_bit").empty();
}

bool isDoubleSlab(Block const& block) {
    auto const& blockType = block.getBlockType();
    return blockType.isSlabBlock()
        && static_cast<SlabBlock const&>(blockType).mIsDouble;
}

bool slabTrialEnabled() {
    char value[2]{};
    return GetEnvironmentVariableA("LHOLO_EASYMULTI_DOUBLE_SLAB_TEST",value,2)==1 && value[0]=='1';
}

// Only the actual reciprocal SDK slab pair with matching inventory variant.
bool singleForDouble(Block const& single, Block const& full) {
    if (!single.getBlockType().isSlabBlock() || isDoubleSlab(single) || !isDoubleSlab(full)) return false;
    auto const& a = static_cast<SlabBlock const&>(single.getBlockType());
    auto const& b = static_cast<SlabBlock const&>(full.getBlockType());
    return a.mOtherSlab.get().getString() == full.getTypeName()
        && b.mOtherSlab.get().getString() == single.getTypeName();
}

bool slabPair(Block const& single, Block const& full, ItemStack const& held) {
    if (!singleForDouble(single,full)) return false;
    if (held.isNull()) return false;
    // Modern named variants have no collectible double item. Legacy shared
    // IDs still need the native variant check.
    auto const& name = full.getTypeName();
    if (block::isVanillaDoubleSlab(name) && name != "minecraft:double_wooden_slab"
        && !name.starts_with("minecraft:double_stone_block_slab")
        && !name.starts_with("minecraft:double_stone_slab"))
        return held.getTypeName() == single.getTypeName();
    auto const one = single.getBlockType().asItemInstance(single,nullptr);
    if (!block::hasUsableItem(one) || one.getIdAux() != held.getIdAux()) return false;
    auto const two = full.getBlockType().asItemInstance(full,nullptr);
    return block::hasUsableItem(two) && one.getIdAux() == two.getIdAux();
}

bool wouldMergeClickedSlab(Block const& ghost, Block const& support) {
    if (!ghost.getBlockType().isSlabBlock() || !support.getBlockType().isSlabBlock()
        || isDoubleSlab(ghost) || isDoubleSlab(support)) {
        return false;
    }

    ItemInstance const ghostItem = ghost.getBlockType().asItemInstance(ghost, nullptr);
    ItemInstance const supportItem = support.getBlockType().asItemInstance(support, nullptr);
    return block::hasUsableItem(ghostItem) && block::hasUsableItem(supportItem)
        && ghostItem.getIdAux() == supportItem.getIdAux();
}

// RuntimeId is intentionally retained for ordinary blocks. For the three
// reported placement-controlled families, compare only the states that the
// click face/player rotation determines. Other permutation bits may be updated
// from neighbours after placement and must not suppress a correct action.
bool placementPredictionMatches(
    Block const& predicted,
    Block const& ghost,
    Block const* expectedDoorUpper = nullptr
) {
    if (block::placeableBaseName(predicted.getTypeName())
        != block::placeableBaseName(ghost.getTypeName())) return false;

    auto const& name = ghost.getTypeName();
    if (detail::isVanillaLeaves(name)) return manualSerializedPlacementMatches(predicted, ghost);
    auto const required=detail::supportOrientation(ghost,serializedState);
    if(required.kind!=detail::SupportOrientation::Free)
        return required.value>=0 && required==detail::supportOrientation(predicted,serializedState);
    // Bamboo placement has no player-controlled orientation; age/leaves/
    // thickness are updated dynamically by the engine.
    if (name == "minecraft:bamboo") return true;
    if (name.ends_with("_stairs")) {
        return sameSerializedState(predicted, ghost, "weirdo_direction")
            && sameSerializedState(predicted, ghost, "upside_down_bit");
    }
    // A slab's top/bottom half is chosen by the click face and hit height, so it
    // must be matched explicitly 窶・otherwise a bottom-slab prediction (the first
    // click candidate) can satisfy a top-slab ghost and place the wrong half.
    // Newer versions store the half as minecraft:vertical_half, older ones as
    // top_slot_bit; a double slab has neither and stays on the strict compare.
    if (ghost.getBlockType().isSlabBlock() && !isDoubleSlab(ghost)) {
        if (!serializedState(ghost, "minecraft:vertical_half").empty())
            return sameSerializedState(predicted, ghost, "minecraft:vertical_half");
        if (!serializedState(ghost, "top_slot_bit").empty())
            return sameSerializedState(predicted, ghost, "top_slot_bit");
    }
    if (!serializedState(ghost, "torch_facing_direction").empty()) {
        return sameSerializedState(predicted, ghost, "torch_facing_direction");
    }
    if (!serializedState(ghost, "pillar_axis").empty()) {
        return sameSerializedState(predicted, ghost, "pillar_axis");
    }
    if (isTwoBlockDoor(ghost)) {
        // A door item places both cells. The lower ghost owns direction,
        // the upper owns the hinge. Open is a post-placement interaction state,
        // not selected by the DoorItem use, in every assisted-placement mode.
        // 26.51 structures may expose either the new
        // cardinal string key or the legacy integer direction key.
        bool matched = sameSerializedState(predicted, ghost, "upper_block_bit")
            && sameFirstPresentSerializedState(
                predicted, ghost, "minecraft:cardinal_direction", "direction"
            );
        if (matched && expectedDoorUpper) {
            std::string const expectedHinge = serializedState(*expectedDoorUpper, "door_hinge_bit");
            matched = !expectedHinge.empty()
                && serializedState(predicted, "door_hinge_bit") == expectedHinge;
        }
        return matched;
    }

    // High-use redstone/mechanical families have placement-controlled direction
    // plus runtime/user-controlled states (powered, triggered, toggle, open,
    // crafting, delay/mode). Require the direction exactly, then deliberately
    // ignore those post-placement states so a valid plan is not rejected.
    if (detail::placementDirectionRule(name) != detail::PlacementDirectionRule::None) {
        return placementDirectionMatches(predicted, ghost);
    }

    // These families have no player-controlled orientation at placement; their
    // serialized states are entirely environment-driven. Identity was already
    // checked above, so signal/attachment changes must not block placement.
    if (detail::isEnvironmentOnlyPlacementBlock(name)) return true;
    // A runtime lit/heat variant (lit lamp/ore, burning furnace) is placed as its
    // base block and switched on by the game afterwards, so the names only matched
    // after normalization and the runtime id is expected to differ. Accept on
    // facing where directional (furnaces), otherwise unconditionally (lamp/ore).
    if (block::placeableBaseName(ghost.getTypeName()) != ghost.getTypeName()) {
        if (!serializedState(ghost, "facing_direction").empty())
            return sameSerializedState(predicted, ghost, "facing_direction");
        if (!serializedState(ghost, "minecraft:cardinal_direction").empty())
            return sameSerializedState(predicted, ghost, "minecraft:cardinal_direction");
        return true;
    }
    // Bedrock owns neighbour-derived placement-state tolerance (walls, fences,
    // panes, bars and future equivalents). Keep specialized player-controlled
    // states above strict, then defer all remaining exceptions to the official
    // API instead of maintaining block-name suffix lists.
    if (ghost.getBlockType().allowStateMismatchOnPlacement(predicted, ghost)) return true;
    if (predicted == ghost) return true;
    // Official mismatch tolerance in 26.51 may return false for thin panes,
    // iron/copper bars, fences and walls whose neighbors establish connection
    // flags only after native placement. Auto and Range must get the same narrow
    // connectivity exception that Manual mode already has: require an exact
    // vanilla base name and equality of every NON-connection serialized state.
    // Do not relax unknown/custom families, orientation, dye identity or the
    // completion verifier. A real server still validates the transaction.
    if (detail::isVanillaConnectivityPlacementBlock(name)
        && manualSerializedPlacementMatches(predicted, ghost)) return true;
    return placementState().manualMode() && manualSerializedPlacementMatches(predicted, ghost);
}

bool resolveOrientedPlacement(
    LocalPlayer&            player,
    BlockSource&            region,
    PlacementContext const& context,
    BlockPos const&         cell,
    Block const&            ghost,
    int                     itemAux,
    Block const*            itemBlock,
    ProjectionTarget&       out
) {
    telemetry::ScopedTimer planTimer(telemetry::Stage::Plan);
    bool const strictStairs = ghost.getTypeName().ends_with("_stairs");
    bool const ladder=ghost.getTypeName()=="minecraft:ladder";
    bool const trapdoor=detail::placementDirectionRule(ghost.getTypeName())==detail::PlacementDirectionRule::Trapdoor;
    // Until a successful candidate is found, a directional plan has no proven
    // legal native target. This is a classification, not a server result.
    out.orientationClass = detail::NativeOrientationClass::NoLegalCandidate;
    out.itemSpecificPrediction = itemBlock != nullptr;
    // Reject stale projection targets before any orientation search.
    auto const& placing = itemBlock ? *itemBlock : ghost;
    bool const lichen=ghost.getTypeName()=="minecraft:glow_lichen";
    bool const doubleSlab = isDoubleSlab(ghost);
    if (doubleSlab) {
        if (!itemBlock || !singleForDouble(*itemBlock,ghost) || !region.getExtraBlock(cell).isAir()) return false;
        auto const& live = region.getBlock(cell);
        if (!live.isAir()) {
            int const face = slabMergeFace(live,ghost);
            Vec3 const hit{cell.x+.5f,cell.y+.5f,cell.z+.5f};
            if (face < 0 || !isWithinPlacementReach(context,hit)
                || !placementPathVisible(region,context.eye,hit,cell,cell)) return false;
            out = ProjectionTarget{cell,cell,static_cast<uchar>(face),&ghost,hit};
            out.orientationClass = detail::NativeOrientationClass::Stable;
            out.itemSpecificPrediction = true;
            return true;
        }
    }
    if (!region.getBlock(cell).isAir() && !canAddGlowLichenFace(region.getBlock(cell),ghost)) return false;
    if(lichen) {
        int const current=currentGlowLichenMask(region.getBlock(cell));
        int const expected=detail::glowLichenMask(serializedState(ghost,"multi_face_direction_bits"));
        if(!detail::glowLichenNeedsFace(current,expected))return false;
        // One missing face per action, verified by the genuine native predictor.
        // This is a dedicated non-burst route, not a change to rotation delivery.
        for(uchar sf=0;sf<6;++sf) {
            int const bit=detail::glowLichenSupportBit(sf);
            if(!(expected&bit)||(current&bit))continue;
            auto const at=neighborOf(cell,sf);
            if(!detail::isValidPlacementSupport(region, at, placing) || detail::isInteractivePlacementSupport(region.getBlock(at)))continue;
            uchar const face=oppositeFace(sf);
            bool matched=false;
            forEachClickCandidate(cell,sf,[&](Vec3 const& clickPos){
                if(matched || !isWithinPlacementReach(context,clickPos)
                    || !placementPathVisible(region,context.eye,clickPos,cell,at))return;
                Vec3 const relative{clickPos.x-at.x,clickPos.y-at.y,clickPos.z-at.z};
                auto const& source=itemBlock?*itemBlock:ghost;
                auto const& predicted=source.getBlockType().getPlacementBlock(player,cell,face,relative,itemAux);
                if(predicted.getTypeName()!="minecraft:glow_lichen"
                    || !detail::glowLichenNextFaceMatches(current,expected,
                        detail::glowLichenMask(serializedState(predicted,"multi_face_direction_bits")),sf))return;
                out=ProjectionTarget{cell,at,face,&ghost,clickPos};
                out.orientationClass=detail::NativeOrientationClass::Stable;
                out.itemSpecificPrediction=itemBlock!=nullptr;
                matched=true;
            });
            if(matched)return true;
        }
        return false;
    }

    Block const* expectedDoorUpper = nullptr;
    bool const   isDoor = isTwoBlockDoor(ghost);

    if (isDoor) {
        // The upper projected half is never an independent placement target.
        // One DoorItem use on the lower cell creates both halves.
        if (serializedState(ghost, "upper_block_bit") != "0") return false;
        BlockPos const upperCell = neighborOf(cell, static_cast<uchar>(Facing::Name::Up));
        // The upper cell must be free for the door's second half.
        if (!region.getBlock(upperCell).isAir()) return false;
        // When the upper half is visible we use its hinge to verify the placement
        // exactly. When a layer cut hides it, the cell is not in the query-able
        // virtual world (hasBlock=false) 窶・we still place the door and let the
        // hinge be best-effort, since one DoorItem use creates both halves anyway.
        auto const upper = projection::queryPlacementProjection(player, upperCell);
        if (upper.block && upper.missing && upper.block->getTypeName() == ghost.getTypeName()
            && serializedState(*upper.block, "upper_block_bit") == "1") {
            expectedDoorUpper = upper.block;
        } else if (placementState().easyMultiMode() && upper.block) {
            return false; // A visible incompatible upper is not a layer cut.
        }
        // DoorBlock::mayPlace is the official two-cell/support validation. It is
        // intentionally used only for doors; treating it as a universal gate
        // previously rejected valid stairs and wall-mounted blocks.
        if (!ghost.getBlockType().mayPlace(region, cell)) return false;
    }

    // A side click on a half slab must hit its occupied half regardless of
    // what item is being placed. The predictor determines the NEW block, not
    // whether the clicked support actually has a face at this hit height.
    auto const hitsRealSupportHalf = [&](BlockPos const& at, uchar face, Vec3 const& clickPos) {
        if (at == cell || face == static_cast<uchar>(Facing::Name::Up)
            || face == static_cast<uchar>(Facing::Name::Down)) return true;
        Block const& support = region.getBlock(at);
        if (!support.getBlockType().isSlabBlock() || isDoubleSlab(support)) return true;
        std::string half = serializedState(support, "minecraft:vertical_half");
        if (half.empty()) {
            std::string const legacy = serializedState(support, "top_slot_bit");
            if (legacy == "1") half = "top";
            else if (legacy == "0") half = "bottom";
        }
        float const height = clickPos.y - static_cast<float>(at.y);
        return (half == "top" && height > 0.5f && height < 1.0f)
            || (half == "bottom" && height > 0.0f && height < 0.5f);
    };

    // Only the active native-only route rejects native-ineligible candidates.
    // The explicit QA legacy comparator must retain its air-mPos coverage.
    // Continue to another legal face before sending, never after uncertainty.
    bool const nativeOnlyRoute = detail::qaNativeOnly() && !detail::qaLegacyComparator();
    auto const nativeCandidateEligible = [&](BlockPos const& at, Vec3 const& clickPos) {
        if (at != cell && !detail::isValidPlacementSupport(region, at, placing)) return false;
        return !nativeOnlyRoute || (at != cell
            && !detail::isInteractivePlacementSupport(region.getBlock(at))
            && placementPathVisible(region, context.eye, clickPos, cell, at));
    };

    // Only accept a real support and a click point for which the official
    // placement predictor reproduces the complete projected block state.
    // Do not call BlockSource::mayPlace here: LHolo sends a legacy transaction
    // directly, while mayPlace belongs to the full vanilla interaction path;
    // treating its result as a hard gate blocked valid torch/stair placements.
    auto const required=detail::supportOrientation(ghost,serializedState);
    bool reachedPrediction = false;
    auto const tryPlacement = [&](BlockPos const& at, uchar face, Vec3 const& clickPos, ProjectionTarget& result) {
        if(required.kind!=detail::SupportOrientation::Free &&
            (at==cell || face>=6 || neighborOf(at,face)!=cell || region.getBlock(at).isAir()
             || !required.accepts(face,true,detail::supportOrientation(region.getBlock(at),serializedState)))) return false;
        // Stairs must click a REAL support block, not the synthetic air-mPos
        // fallback: unsupported air interactions can resolve a different half.
        if ((strictStairs || ladder || trapdoor) && at == cell) return false;
        // Interactive supports use the sneak-protected explicit-use route.
        // Keep the native-only QA restriction in nativeCandidateEligible.
        if((trapdoor || strictStairs) && face>=2) {
            auto const half=serializedState(ghost,"upside_down_bit");
            float const y=clickPos.y-static_cast<float>(at.y);
            if((half=="1" && y<=0.5f)||(half=="0" && y>=0.5f))return false;
        }
        if (!nativeCandidateEligible(at, clickPos)) return false;
        if (!hitsRealSupportHalf(at, face, clickPos)) return false;
        if (!isWithinPlacementReach(context, clickPos)) return false;
        // Floor/column candidates can be outside the ordinary crosshair path.
        // The high-speed variant must still prove the click face is visible.
        if (placementState().easyMultiMode()
            && !placementPathVisible(region, context.eye, clickPos, cell, at)) return false;

        // Mirror the official use-on chain: `at` is the block being clicked,
        // matching GameMode::useItemOn(... at, face, hit ...) and the
        // transaction's mPos. Passing the target air cell here made mounted
        // blocks see no support and gave stairs the wrong placement context.
        Vec3 const relativeClick{
            clickPos.x - static_cast<float>(at.x),
            clickPos.y - static_cast<float>(at.y),
            clickPos.z - static_cast<float>(at.z),
        };
        // BlockItem first converts the clicked support position to the target
        // placement cell, then asks the block for its permutation. Feed the same
        // target position and relative hit vector used by the item-use path.
        // When the real stack exposes its block, predict through that item
        // type instead of the ghost type; a mismatching item must fail closed.
        Block const& predictionSource = itemBlock ? *itemBlock : ghost;
        reachedPrediction = true;
        Block const& predicted = predictionSource.getBlockType().getPlacementBlock(
            player, cell, face, relativeClick, itemAux
        );
        if (doubleSlab) {
            if (at == cell || !singleForDouble(predicted,ghost)
                || slabMergeFace(region.getBlock(at),ghost) == face) return false;
        } else if (!placementPredictionMatches(predicted, ghost, expectedDoorUpper)) return false;
        if (placementState().easyMultiMode() && itemBlock
            && (coverageGlass(ghost.getTypeName())
                || (ghost.getBlockType().isSlabBlock() && !isDoubleSlab(ghost))
                || !serializedState(ghost, "pillar_axis").empty())) {
            if (!coverageMatches(ghost, predicted)) return false;
            if (ghost.getBlockType().isSlabBlock() && face >= 2 && relativeClick.y == 0.5f)
                return false;
        }

        result = ProjectionTarget{cell, at, face, &ghost, clickPos};
        result.itemSpecificPrediction = itemBlock != nullptr;
        if (isDoor && placementState().easyMultiMode() && expectedDoorUpper) {
            auto const above = neighborOf(cell, 1);
            detail::DoorPlacementPlan plan{packBlockPos(above), expectedDoorUpper->mNetworkId};
            if (face != 1 || at != neighborOf(cell,0)
                || !detail::captureDoorNeighbors(region,cell,plan)) return false;
            result.door = plan;
        }
        return true;
    };

    auto const searchCurrentRotation = [&](ProjectionTarget& result) {
        // Hopper and torch orientation is determined by the clicked support
        // face, not by arbitrary player rotation. The projection already gives
        // us that support direction, so use it directly instead of depending on
        // getPlacementBlock's version-sensitive prediction for these families.
        if(ladder) {
            auto const sf=deterministicSupportDirection(ghost);
            if(!sf)return false;
            auto const at=neighborOf(cell,*sf);
            if(!detail::isValidPlacementSupport(region, at, placing))return false;
            bool matched=false;
            forEachClickCandidate(cell,*sf,[&](Vec3 const& clickPos){
                if(matched || !nativeCandidateEligible(at,clickPos)
                    || !hitsRealSupportHalf(at,oppositeFace(*sf),clickPos)
                    || !isWithinPlacementReach(context,clickPos)
                    || (placementState().easyMultiMode() && !placementPathVisible(region,context.eye,clickPos,cell,at)))return;
                // Wall-attached ladder orientation is determined by the clicked face.
                result=ProjectionTarget{cell,at,oppositeFace(*sf),&ghost,clickPos};
                matched=true;
            });
            return matched;
        }
        if (auto const supportDirection = deterministicSupportDirection(ghost)) {
            BlockPos const at = neighborOf(cell, *supportDirection);
            if (detail::isValidPlacementSupport(region, at, placing)) {
                uchar const face = oppositeFace(*supportDirection);
                bool matched = false;
                forEachClickCandidate(cell, *supportDirection, [&](Vec3 const& clickPos) {
                    if (matched || !nativeCandidateEligible(at, clickPos)
                        || !hitsRealSupportHalf(at, face, clickPos)
                        || !isWithinPlacementReach(context, clickPos)) return;
                    result = ProjectionTarget{cell, at, face, &ghost, clickPos};
                    matched = true;
                });
                if (matched) return true;
            }
        }

        // Ordinary opaque full blocks dominate large builds. Try the nearest
        // sensible support once before the exhaustive face/height search. If
        // vanilla prediction disagrees we fall back unchanged, so this is only
        // a successful-common-case shortcut and cannot loosen placement rules.
        if (placementState().easyMultiMode() && itemBlock && coverageExpansion(ghost.getTypeName())) {
            // Give an existing full face priority over a thin neighbor or a
            // back face. A failed probe has not selected equipment or sent use.
            for (uchar sf=0; sf<6; ++sf) {
                auto const at=neighborOf(cell,sf);
                auto const& support=region.getBlock(at);
                if (!coverageFullSupport(support) && !coverageGlass(support.getTypeName())) continue;
                if (detail::isInteractivePlacementSupport(support)) continue;
                bool matched=false;
                forEachClickCandidate(cell,sf,[&](Vec3 const& click) {
                    if (matched) return;
                    float const side=sf<2 ? context.eye.y-click.y
                        : sf<4 ? context.eye.z-click.z : context.eye.x-click.x;
                    if (sf%2 ? side>=0 : side<=0) return;
                    matched=tryPlacement(at,oppositeFace(sf),click,result);
                });
                if (matched) return true;
            }
        }
        if (isFastOpaquePlacementCandidate(ghost)) {
            Vec3 approach{
                static_cast<float>(cell.x) + 0.5f - context.eye.x,
                static_cast<float>(cell.y) + 0.5f - context.eye.y,
                static_cast<float>(cell.z) + 0.5f - context.eye.z,
            };
            float const lengthSquared =
                approach.x * approach.x + approach.y * approach.y + approach.z * approach.z;
            if (lengthSquared > 0.0001f) {
                float const inverseLength = 1.0f / std::sqrt(lengthSquared);
                approach = {
                    approach.x * inverseLength,
                    approach.y * inverseLength,
                    approach.z * inverseLength,
                };
            }
            auto const preferred = selectPlacementTarget(region, cell, approach, &placing);
            Vec3 clickPos{
                static_cast<float>(preferred.at.x) + 0.5f,
                static_cast<float>(preferred.at.y) + 0.5f,
                static_cast<float>(preferred.at.z) + 0.5f,
            };
            if (preferred.at != cell && validFace(preferred.face)) {
                auto const& faceOffset = Facing::DIRECTION()[preferred.face];
                clickPos.x += static_cast<float>(faceOffset.x) * 0.5f;
                clickPos.y += static_cast<float>(faceOffset.y) * 0.5f;
                clickPos.z += static_cast<float>(faceOffset.z) * 0.5f;
            }
            if (tryPlacement(preferred.at, preferred.face, clickPos, result)) return true;
        }

        uchar const firstSupport = isDoor ? static_cast<uchar>(Facing::Name::Down) : 0;
        uchar const supportEnd   = isDoor ? firstSupport + 1 : 6;
        // Prefer ordinary supports: avoid sneak latency whenever the same
        // exact projected permutation has a non-interactive placement face.
        for (bool interactivePass : {false,true}) {
          for (uchar sf = firstSupport; sf < supportEnd; ++sf) {
            BlockPos const at = neighborOf(cell, sf);
            Block const& support = region.getBlock(at);
            if (support.isAir() || detail::isInteractivePlacementSupport(support)!=interactivePass) continue;
            // A matching slab only merges into a double slab when clicked from
            // below/above; a side slab is a valid support that places into the
            // target cell, so a slab-next-to-slab must not skip it.
            bool const verticalSupport = sf == static_cast<uchar>(Facing::Name::Down)
                || sf == static_cast<uchar>(Facing::Name::Up);
            if (!detail::isValidPlacementSupport(region, at, placing)
                || (verticalSupport && wouldMergeClickedSlab(ghost, support))) continue;

            uchar const face = oppositeFace(sf);
            bool matched = false;
            bool const preferHighSideHit = !verticalSupport && ghost.getBlockType().isSlabBlock()
                && (serializedState(ghost, "minecraft:vertical_half") == "top"
                    || serializedState(ghost, "top_slot_bit") == "1");
            auto const attemptClick = [&](Vec3 const& clickPos) {
                if (matched) return;
                if (tryPlacement(at, face, clickPos, result)) matched = true;
            };
            // For a top slab, try the unambiguous interior upper hit before a
            // center-plane hit that may predict top yet resolve differently in
            // native use-on. Preserve the ordinary midpoint as a fallback if
            // the upper hit is unreachable or its prediction does not match.
            if (preferHighSideHit) {
                forEachClickCandidate(cell, sf, [&](Vec3 const& clickPos) {
                    if (clickPos.y - static_cast<float>(at.y) == 0.75f) attemptClick(clickPos);
                });
            }
            if (!matched) {
                forEachClickCandidate(cell, sf, [&](Vec3 const& clickPos) {
                    if (!preferHighSideHit || clickPos.y - static_cast<float>(at.y) != 0.75f)
                        attemptClick(clickPos);
                });
            }
            if (matched) return true;
          }
        }

        // The server may reinterpret a synthetic face on air. Never rely on
        // this fallback for a log axis or an end rod direction.
        if(required.kind!=detail::SupportOrientation::Free) return false;
        // DoorItem only accepts a floor-supported lower cell and creates its
        // upper half itself; never use the floating/air-mPos fallback for doors.
        if (isDoor || ladder || trapdoor) return false;
        // A slab's half follows the click height, but this air-mPos fallback
        // predicts from the clicked face 窶・the two diverge (a low click for a top
        // slab passes the predictor yet the server places the bottom half). Slabs
        // place through a real support above/beside (handled above); skip the
        // fallback so a wrong-half slab is never sent.
        if (ghost.getBlockType().isSlabBlock()) return false;

        float const cx = static_cast<float>(cell.x);
        float const cy = static_cast<float>(cell.y);
        float const cz = static_cast<float>(cell.z);
        for (uchar face = 0; face < 6; ++face) {
            if (tryPlacement(cell, face, Vec3{cx + 0.5f, cy + 0.25f, cz + 0.5f}, result)) return true;
            if (tryPlacement(cell, face, Vec3{cx + 0.5f, cy + 0.75f, cz + 0.5f}, result)) return true;
        }
        return false;
    };

    if (searchCurrentRotation(out)) {
        out.orientationClass = detail::NativeOrientationClass::Stable;
        bool const syncOriented = out.door.has_value() || strictStairs
            || trapdoor
            || (!ladder && detail::placementDirectionRule(ghost.getTypeName())
                != detail::PlacementDirectionRule::None);
        if (syncOriented) {
            // A correct local predictor is not proof that the remote player
            // rotation has reached the server. Force the SAME native AuthInput
            // tick to carry the use and validate its genuine rotation first.
            auto const& actual=player.getRotation();
            out.interactionRotation=detail::PlacementInteractionAngles{actual.x,actual.y};
            out.requireNativeRotationSync=true;
        }
        return true;
    }
    // R19: stairs may be planned at any actual view direction provided the
    // native predictor reproduces the exact requested weirdo_direction and
    // upside_down_bit. Delivery synchronizes BOTH native input rotations to
    // the chosen proven candidate, and restores them after forwarding.
    // Fail closed when no native candidate matches.

    // R13: search only a bounded, proven native interaction rotation matrix.
    // Never map a serialized state to angles by guesswork: every candidate
    // must be accepted by Block::getPlacementBlock and the existing exact
    // direction/half matching rules before it can reach a network packet.
    auto const kind = detail::placementRotationSearch(
        ghost.getTypeName(), isDoor
    );
    // Rotation cannot create a reachable support or a legal hit height.
    // Re-evaluate the geometry on the next tick instead of caching failure.
    if (!reachedPrediction || kind == detail::PlacementRotationSearch::None) return false;
    auto& logicRotation=const_cast<Vec2&>(player.getRotation());
    auto const candidates=detail::makePlacementRotationProbes(
        kind,logicRotation.x,logicRotation.y
    );
    for (std::size_t i=0;i<candidates.size;++i) {
        auto const& candidate=candidates.candidates[i];
        detail::ScopedPlacementRotation rotation(
            logicRotation,candidate.pitch,candidate.yaw
        );
        bool matched=false;
        auto const ok=app::invokeNativeCallback(
            [&] { matched=searchCurrentRotation(out); },
            [](char const* reason) noexcept {
                app::reportNativeCallbackFailure(
                    "Easy Place orientation prediction",reason
                );
            }
        );
        if (!ok) {
            out.orientationClass = detail::NativeOrientationClass::Unknown;
            return false;
        }
        if (matched) {
            out.orientationClass = detail::NativeOrientationClass::NeedsRotation;
            out.interactionRotation=candidate;
            out.requireNativeRotationSync=true;
            // The current view did not reproduce the projected state, so the
            // bounded search had to move the interaction rotation. Counted so a
            // live log can tell "the aim was already right" from "the search
            // rescued it"; the latter is the drift signal for EP-01.
            if (strictStairs) telemetry::count(telemetry::Event::StairRotationDrift);
            return true;
        }
    }
    // A family without a bounded predictor cannot be called "physically
    // impossible"; keep the distinction so QA can separate missing predictor
    // coverage from a legal-candidate search that was actually exhausted.
    if (kind == detail::PlacementRotationSearch::None)
        out.orientationClass = detail::NativeOrientationClass::MissingPredictor;
    return false;
}

void tickRangePlaceImpl(LocalPlayer& player, PlacementContext const& placementContext,
                        ProjectionTarget const* crosshairTarget = nullptr) {
    auto const now = GetTickCount64();
    Vec3 const center = player.getPosition();
    float const radius = static_cast<float>(placementState().radius());
    auto& region = player.getDimensionBlockSource();

    bool const suppressionsActive = placementState().autoPlacementSuppressionsActive(now);
    auto const inventorySnapshot = snapshotInventory(player);
    auto const selectedSlot = player.getSelectedItemSlot();
    ItemFind selectedItem{-1, nullptr};
    if (selectedSlot >= 0 && selectedSlot < kHotbarSlots && !fast::locked(selectedSlot)) {
        auto const& item = player.getInventory().getItem(selectedSlot);
        if (!item.isNull()) selectedItem = {selectedSlot, &item};
    }

    // Crosshair-first when the player is ALREADY holding the right item.
    // Range mode used to ignore the current ray and scan its distance-ordered
    // candidate list, which can spend multiple ticks on impossible oriented
    // plans before it considers the block the player actually wants.
    // The native predictor, reach, suppression and cell-lock gates are the
    // same as the ordinary range loop; this is a scheduling priority only.
    if (crosshairTarget && crosshairTarget->block && selectedItem.item) {
        auto const& focused = *crosshairTarget;
        auto const dx = static_cast<double>(focused.cell.x) + .5
            - static_cast<double>(center.x);
        auto const dy = static_cast<double>(focused.cell.y) + .5
            - static_cast<double>(center.y);
        auto const dz = static_cast<double>(focused.cell.z) + .5
            - static_cast<double>(center.z);
        if (dx*dx + dy*dy + dz*dz
                <= static_cast<double>(radius)*static_cast<double>(radius)
            && (region.getBlock(focused.cell).isAir()
                || observeSlabMerge(focused.cell,region.getBlock(focused.cell),*focused.block))
            && !recentlyPlaced(focused.cell,now)
            && (!suppressionsActive ||
                !placementState().autoPlacementSuppressed(packBlockPos(focused.cell),now))) {
            auto const found = findItemSlot(
                inventorySnapshot,*focused.block,selectedItem
            );
            if (found.slot == selectedSlot) {
                {
                    ProjectionTarget target;
                    if (resolveOrientedPlacement(player,region,placementContext,
                        focused.cell,*focused.block,found.item->getAuxValue(),
                        stackBlock(*found.item),target)) {
                        auto const dispatched = placeBlock(
                            player,target,found.slot,*found.item
                        );
                        if (detail::isPlacementSent(dispatched)) {
                            markSubmittedPlacement(target,now);
                            if(dispatched==detail::PlacementDispatchResult::NativeApplied
                                && region.getBlock(focused.cell).mNetworkId==focused.block->mNetworkId)
                                placementState().recordLocalPlacement(packBlockPos(focused.cell),now,
                                    static_cast<std::uint64_t>(player.getLevel().getCurrentTick().tickID));
                            placementState().noteHotbarSlotUsed(found.slot,now);
                            return;
                        }
                        if (detail::consumesPlacementTick(dispatched)) return;
                    }
                }
            }
        }
    }
    // Fast focused placement must run BEFORE enumerating/sorting the entire
    // radius and competing for the projection lock. In the common case of
    // holding the aimed material, no range scan is needed at all.
    auto candidates = projection::queryMissingCellsInRange(player, center, radius);
    if (candidates.empty()) return;
    auto const start = placementState().rangePlanCursor() % candidates.size();
    int complexPlannedCandidates = 0;
    int fastPlannedCandidates = 0;
    int rotationPlannedCandidates = 0;
    bool resumeFixed = false;
    for (std::size_t offset = 0; offset < candidates.size(); ++offset) {
        auto const candidateIndex = (start + offset) % candidates.size();
        auto const& cand = candidates[candidateIndex];
        BlockPos const cell{cand.x, cand.y, cand.z};

        // Skip stale/already-filled cells before inventory scans and geometry
        // planning. This also handles waterlogged bodies whose solid cell exists.
        if (!region.getBlock(cell).isAir() && !observeSlabMerge(cell,region.getBlock(cell),*cand.block)) continue;

        // Empty suppression state takes one branch for the entire candidate
        // batch; hash lookups happen only during an active ten-second window.
        if (suppressionsActive
            && placementState().autoPlacementSuppressed(packBlockPos(cell), now)) {
            continue;
        }

        // Skip cells placed a moment ago until the server applies them, so a
        // cell is never placed twice mid-round-trip (the slab double-place).
        if (recentlyPlaced(cell, now)) continue;

        auto const found = findItemSlot(inventorySnapshot, *cand.block, selectedItem);
        if (found.slot < 0) continue;

        bool const fastPlan = isFastOpaquePlacementCandidate(*cand.block);
        bool const rotationPlan = detail::placementRotationSearch(
            cand.block->getTypeName(),isTwoBlockDoor(*cand.block)
        ) != detail::PlacementRotationSearch::None;
        if (fastPlan) {
            if (fastPlannedCandidates >= kRangeFastPlanBudgetPerTick) continue;
            ++fastPlannedCandidates;
        } else {
            // Do not return when the complex budget is exhausted: later cheap
            // full-block candidates can still be filled this tick.
            if (complexPlannedCandidates >= kRangePlanBudgetPerTick) continue;
            if (rotationPlan
                && rotationPlannedCandidates >= kRangeRotationPlanBudgetPerTick)
                continue;
            ++complexPlannedCandidates;
            if (rotationPlan) ++rotationPlannedCandidates;
        }

        // Restart after the last admitted plan, not at the sorted prefix on
        // every tick. A permanent prefix of impossible candidates otherwise
        // starves all later complex candidates.
        // Freeze at the FIRST exhausted budget: later fast plans must not move
        // the cursor back past the complex candidates deferred this tick.
        if (!resumeFixed) {
            placementState().setRangePlanCursor((candidateIndex + 1) % candidates.size());
            resumeFixed = complexPlannedCandidates >= kRangePlanBudgetPerTick
                || fastPlannedCandidates >= kRangeFastPlanBudgetPerTick
                || rotationPlannedCandidates >= kRangeRotationPlanBudgetPerTick;
        }

        // Use the actual inventory stack's aux value for the same prediction
        // the server will perform. Reject impossible placements before sending.
        ProjectionTarget target;
        if (!resolveOrientedPlacement(
                player,
                region,
                placementContext,
                cell,
                *cand.block,
                found.item->getAuxValue(),
                stackBlock(*found.item),
                target
            )) {
            continue;
        }

        if (found.slot >= kHotbarSlots) {
            // Back off a rejected swap; see sendInventorySwap and the same
            // logic in tickEasyPlaceImpl.
            if (!canSendAnotherInventorySwap(player, now,/*trustTargetAfterImage=*/false)) continue;
            auto& inventory = player.getInventory();
            int const hotbarSlot = chooseHotbarSwapTarget(player,/*preferRecentFreeSlot=*/true);
            if(hotbarSlot<0)continue;
            auto const& toItem = inventory.getItem(hotbarSlot);
            auto const receipt=makeSwapReceipt(found.slot,hotbarSlot,*found.item,toItem,now);
            if (!sendInventorySwap(found.slot, hotbarSlot, *found.item, toItem)) {
                // No packet was sent. Keep later hotbar candidates eligible in
                // this tick; a local factory/sender failure is not a pending swap.
                continue;
            }
            auto const recorded=placementState().recordInventorySwap(receipt);
            armInventoryResume(player,target,recorded,/*ordinaryEasy=*/false);
            placementState().setNextSwapAt(now + kSwapRetryMs);
            // Protect the destination slot from being the next eviction while
            // the exchange is in flight.
            placementState().noteHotbarSlotUsed(hotbarSlot,now);
            preselectPendingEmptyHotbarSlot(player,hotbarSlot);
            telemetry::count(telemetry::Event::SwapRequested);
            return;
        }
        if (player.getSelectedItemSlot() != found.slot) {
            // The snapshot holds inventory pointers. Equipment callbacks can
            // replace the stack in place, so retain values across both calls.
            auto const identity = [](ItemStack const& item) {
                return std::tuple{swapAux(item),item.getAuxValue(),swapCount(item),swapBlockId(item),
                                  swapNetIdentity(item),swapUserData(item)};
            };
            auto const expected = identity(*found.item);
            auto const expectedGhost = target.block->mNetworkId;
            auto const session = placementState().placementSessionEpoch();
            auto const support = region.getBlock(target.at).mNetworkId;
            auto const destination = region.getBlock(cell).mNetworkId;
            auto const stillValid = [&] {
                auto client = ll::service::getClientInstance();
                if (!client || client->getLocalPlayer()!=&player || !client->isInGameInputEnabled()
                    || structure::isGuiVisible() || placementState().placementSessionEpoch()!=session
                    || &player.getDimensionBlockSource()!=&region || fast::locked(found.slot)
                    || player.getSelectedItemSlot()!=found.slot) return false;
                auto const& live = player.getInventory().getItem(found.slot);
                return !live.isNull() && identity(live)==expected
                    && region.getBlock(cell).mNetworkId==destination
                    && region.getBlock(target.at).mNetworkId==support;
            };
            if (!selectActualHotbarSlot(player, found.slot)) {
                telemetry::count(telemetry::Event::SelectedSlotMismatch);
                return;
            }
            if (!stillValid()) return;
            if (!sendEquipmentBeforeNativeBuild(player, found.slot, player.getInventory().getItem(found.slot))) {
                telemetry::count(telemetry::Event::EquipmentFailed);
                return;
            }
            telemetry::count(telemetry::Event::EquipmentSent);
            if (!stillValid() || target.requireNativeRotationSync) return;
            auto const projected = projection::queryProjection(player,cell);
            if (!projected.block || projected.block->mNetworkId != expectedGhost) return;
            target.block = projected.block;
        }
        auto const result = placeBlock(player, target, found.slot, player.getInventory().getItem(found.slot));
        if (detail::isPlacementSent(result)) {
            markSubmittedPlacement(target,now);
            if(result==detail::PlacementDispatchResult::NativeApplied
                && region.getBlock(cell).mNetworkId==target.block->mNetworkId)
                placementState().recordLocalPlacement(packBlockPos(cell),now,
                    static_cast<std::uint64_t>(player.getLevel().getCurrentTick().tickID));
            placementState().noteHotbarSlotUsed(found.slot,now);
            return;
        }
        // A queued rotation owns the next AuthInput. It is not a failure:
        // do not plan another cell or change slots before native delivery.
        if (detail::consumesPlacementTick(result)) return;
        // One stale/invalid cell must not consume the whole range-placement tick.
    }
}

// Round 8: ordinary Easy Place used to run its hotbar selection only after the
// 40 ms global send floor, the cell lock/suppression gates and the whole
// orientation plan had accepted the aimed cell. The held item therefore stayed
// on the previous material while the crosshair already pointed at a different
// projected block. This phase selects the aimed material (or starts the
// server-synchronized backpack exchange) at the first eligible game tick.
// It never sends a placement and changes no safety gate: the existing dispatch
// path still performs the one-per-tick ItemUse transaction after its own
// checks, and the real selected stack is revalidated immediately before send.
enum class AimPrepare { NotReady, Ready, TickConsumed };

bool sameAimTarget(detail::AimSelectionState const& aim, ProjectionTarget const& target) {
    return target.block && aim.observed
        && aim.targetCell == packBlockPos(target.cell)
        && aim.targetRuntimeId == target.block->mNetworkId;
}

AimPrepare prepareOrdinaryAimSelection(LocalPlayer& player, ProjectionTarget const& target,
                                       std::uint64_t now, PlacementContext const& context, Vec3 const& rawView) {
    if (!target.block) return AimPrepare::NotReady;
    auto& state = placementState();
    auto aim = state.aimSelection();
    bool const sameTarget = sameAimTarget(aim, target);
    // Records the slot left behind by this phase so the next tick can tell a
    // real input/other-owner change from an LHolo-selected slot.
    auto finish = [&](AimPrepare result) {
        aim.lastSelectedSlot = player.getSelectedItemSlot();
        state.setAimSelection(aim);
        return result;
    };
    // A selected slot that differs from what this phase left behind was changed
    // by real hotbar input or another inventory owner. Do not fight it for the
    // same cell; a new aim target re-enables automatic selection.
    if (aim.observed && aim.lastSelectedSlot >= 0
        && player.getSelectedItemSlot() != aim.lastSelectedSlot) {
        aim.equipmentPending = false;
        if (sameTarget && !aim.userOwned) {
            aim.userOwned = true;
            telemetry::count(telemetry::Event::AimUserOverride);
        }
    }
    if (!sameTarget) {
        fast::easyFailure = 0;
        aim.observed = true;
        aim.targetCell = packBlockPos(target.cell);
        aim.targetRuntimeId = target.block->mNetworkId;
        aim.targetFirstSeenAt = now;
        aim.userOwned = false;
    }
    // These guards describe a cell that must not be placed yet. Do not perform
    // a speculative selection for a suppressed or just-placed cell.
    bool const suppressed = state.autoPlacementSuppressionsActive(now)
        && state.autoPlacementSuppressed(packBlockPos(target.cell), now);
    if (suppressed || recentlyPlaced(target.cell, now)) return finish(AimPrepare::NotReady);

    bool protectedMatch = false;
    auto const found = findItemSlot(player, *target.block, &protectedMatch);
    auto stop = [&](fast::Stop reason) {
        fast::reportEasy(reason,now,aim.targetFirstSeenAt);
        return finish(AimPrepare::TickConsumed);
    };
    if (aim.userOwned) {
        // Honour the player's deliberate choice unless they themselves
        // selected the material this aim requires.
        if (found.slot < 0 || found.slot >= kHotbarSlots
            || player.getSelectedItemSlot() != found.slot) {
            return finish(AimPrepare::NotReady);
        }
        aim.userOwned = false;
    }
    if (found.slot < 0) {
        telemetry::count(telemetry::Event::NoMaterial);
        return stop(protectedMatch ? fast::Stop::Locked : fast::Stop::Material);
    }
    // These families can never use a floating click. Check for a real
    // support before selecting the hand or starting a backpack exchange.
    auto const& name = target.block->getTypeName();
    bool const door = isTwoBlockDoor(*target.block);
    bool const needsHand = detail::placementRotationSearch(name,door)
        != detail::PlacementRotationSearch::None;
    if (found.slot != player.getSelectedItemSlot()
        && (name.ends_with("_stairs") || name.ends_with("_trapdoor") || name=="minecraft:trapdoor"
            || name=="minecraft:ladder" || door)) {
        auto& region = player.getDimensionBlockSource();
        bool supported = false;
        auto const* placing = stackBlock(*found.item);
        for (uchar side = 0; side < (door ? 1 : 6); ++side) {
            auto const pos = neighborOf(target.cell,side);
            if (!region.getBlock(pos).isAir()
                && detail::isValidPlacementSupport(region,pos,placing ? *placing : *target.block)) {
                forEachClickCandidate(target.cell, side, [&](Vec3 const& point) {
                    if (isWithinPlacementReach(context,point)) supported = true;
                });
                if (supported) break;
            }
        }
        if (!supported) return stop(fast::Stop::Support);
        if (door && (serializedState(*target.block,"upper_block_bit")!="0"
            || !region.getBlock(neighborOf(target.cell,1)).isAir()
            || !target.block->getBlockType().mayPlace(region,target.cell))) return stop(fast::Stop::Prediction);
    }
    // Some directional predictors inspect the actual hand. Only preflight
    // when a block-backed item can be predicted without selecting it first.
    // Leave directional hotbar changes to the reversible prediction step.
    // Otherwise its originalSelectedSlot would already be the speculative slot.
    if (needsHand && found.slot < kHotbarSlots && found.slot != player.getSelectedItemSlot())
        return finish(AimPrepare::Ready);
    if (found.slot!=player.getSelectedItemSlot() && stackBlock(*found.item) && !needsHand) {
        ProjectionTarget probe{};
        if(!resolveOrientedPlacement(player,player.getDimensionBlockSource(),context,
            target.cell,*target.block,found.item->getAuxValue(),stackBlock(*found.item),probe))
            return stop(fast::Stop::Prediction);
    }
    auto selectFoundHotbar = [&](ItemFind const& hotbar) -> AimPrepare {
        if (player.getSelectedItemSlot() != hotbar.slot) {
            if (!selectActualHotbarSlot(player, hotbar.slot)) {
                telemetry::count(telemetry::Event::SelectedSlotMismatch);
                return stop(fast::Stop::Equipment);
            }
            aim.selectedSlot = hotbar.slot;
            aim.selectedAux = hotbar.item->getAuxValue();
            aim.equipmentPending = true;
            telemetry::count(telemetry::Event::AimPreselect);
            telemetry::counters().observeAimSelection(
                now >= aim.targetFirstSeenAt ? now - aim.targetFirstSeenAt : 0);
        }
        return finish(AimPrepare::Ready);
    };
    if (found.slot >= kHotbarSlots) {
        // Start the same server-authoritative exchange that the dispatch path
        // would start, just earlier (possibly during the send floor). The item
        // still cannot be placed until its local after-image is observed.
        if (!canSendAnotherInventorySwap(player, now, /*trustTargetAfterImage=*/true)) {
            telemetry::count(telemetry::Event::InventorySwapBlocked);
            return finish(AimPrepare::TickConsumed);
        }
        auto& inventory = player.getInventory();
        int const hotbarSlot = chooseHotbarSwapTarget(player, /*preferRecentFreeSlot=*/true);
        if(hotbarSlot<0)return stop(fast::protectedSlots.load() ? fast::Stop::Locked : fast::Stop::Inventory);
        bool const nativeEnabled = detail::native_inventory_swap::nativeSwapEnabled(player);
        if (nativeEnabled) {
            // Native Legacy swap runs on the first eligible aim tick; its
            // inventory order and actual after-image validation stay unchanged.
            auto const session=state.placementSessionEpoch();
            auto const input=state.manualInputEpoch();
            auto const selected=player.getSelectedItemSlot();
            auto* const level=&player.getLevel();
            auto const dimension=player.getDimensionId();
            auto const runtime=static_cast<std::uint64_t>(player.getRuntimeID());
            if (!tryNativePredictedSwap(player, found.slot, hotbarSlot)) return finish(AimPrepare::TickConsumed);
            auto client=ll::service::getClientInstance();
            if(!client || client->getLocalPlayer()!=&player || !client->isInGameInputEnabled()
                || structure::isGuiVisible() || !state.enabled() || state.manualMode()
                || state.rangeEnabled() || state.easyMultiMode()
                || state.placementSessionEpoch()!=session || state.manualInputEpoch()!=input
                || player.getSelectedItemSlot()!=selected || &player.getLevel()!=level
                || player.getDimensionId()!=dimension || static_cast<std::uint64_t>(player.getRuntimeID())!=runtime
                || detail::rotationPlacementBusy(player) || detail::nativeBuildBusy(player)) {
                detail::native_inventory_swap::failed=true;
                return AimPrepare::TickConsumed;
            }
            state.noteHotbarSlotUsed(hotbarSlot, now);
            // Both slots were verified by the native transaction. Recheck
            // only its actual destination here. Dispatch still re-reads the
            // live inventory, selection and ghost after callback boundaries.
            auto const& live=player.getInventory().getItem(hotbarSlot);
            auto const want=block::makePlacementItem(*target.block);
            if (live.isNull() || !matchesPlacementItem(live,*target.block,want,want)) {
                detail::native_inventory_swap::failed = true;
                return finish(AimPrepare::TickConsumed);
            }
            if (hotbarSlot==selected) {
                aim.selectedSlot=selected;
                aim.selectedAux=live.getAuxValue();
                aim.equipmentPending=true;
            }
            // A completed transfer is independent of the old crosshair.
            // Keep the stack cached, without selecting it on a stale aim.
            auto const eye=player.getEyePos(), view=player.getViewVector(1.f);
            if (fast::locked(hotbarSlot) || eye.x!=context.eye.x || eye.y!=context.eye.y
                || eye.z!=context.eye.z || view.x!=rawView.x || view.y!=rawView.y || view.z!=rawView.z)
                return finish(AimPrepare::TickConsumed);
            ItemFind const arrived{hotbarSlot,&live};
            auto const result = selectFoundHotbar(arrived);
            if (result != AimPrepare::Ready) { detail::native_inventory_swap::failed = true; return finish(AimPrepare::TickConsumed); }
            // The held stack changed even if the selected slot number did not.
            aim.selectedSlot = hotbarSlot;
            aim.selectedAux = arrived.item->getAuxValue();
            aim.equipmentPending = true;
            return finish(AimPrepare::Ready);
        }
        auto const& toItem = inventory.getItem(hotbarSlot);
        auto const receipt = makeSwapReceipt(found.slot, hotbarSlot, *found.item, toItem, now);
        int const incomingAux=found.item->getAuxValue();
        if (!sendInventorySwap(found.slot, hotbarSlot, *found.item, toItem))
            return finish(AimPrepare::TickConsumed);
        auto const recorded = state.recordInventorySwap(receipt);
        state.setNextSwapAt(recorded.retryAt);
        state.noteHotbarSlotUsed(hotbarSlot, now);
        preselectPendingEmptyHotbarSlot(player, hotbarSlot);
        if (player.getSelectedItemSlot() == hotbarSlot) {
            // Refilling the already-selected slot also changes the held item.
            // The empty destination slot is now locally selected while its
            // server exchange is in flight. Defer the MobEquipment until the
            // after-image actually places the item in that slot, but remember
            // that the dispatch tick still has to announce it.
            aim.selectedSlot = hotbarSlot;
            aim.selectedAux = incomingAux;
            aim.equipmentPending = true;
        }
        armInventoryResume(player, target, recorded, /*ordinaryEasy=*/true);
        telemetry::count(telemetry::Event::SwapRequested);
        telemetry::count(telemetry::Event::AimPreselectSwap);
        // A target echo may be delivered inside sendInventorySwap, before
        // the ticket exists. Use the same exact proof as the packet callback
        // without waiting for the source echo or another simulation tick.
        if (inventorySwapAfterImage(player, recorded, now, /*trustTargetAfterImage=*/true)
            && exactResumeTarget(player, recorded, now)) {
            tSwapTraceSerial = recorded.serial;
            telemetry::swapPhases().mark(recorded.serial, telemetry::SwapPhase::Ready, now);
            aim.swapTrace = state.inventoryResumeTicket();
            state.clearInventorySwap();
            auto const arrived = findItemSlot(player, *target.block);
            if (arrived.slot >= 0 && arrived.slot < kHotbarSlots) {
                telemetry::count(telemetry::Event::InventoryResumeSynchronous);
                return selectFoundHotbar(arrived);
            }
        }
        // finish() records the preselected slot as this phase's own selection.
        return finish(AimPrepare::TickConsumed);
    }
    return selectFoundHotbar(found);
}

bool verifiedBottomSlab(Block const& block, Block const& full, ItemStack const& held) {
    auto const half = serializedState(block,"minecraft:vertical_half");
    auto const old = serializedState(block,"top_slot_bit");
    return (half == "bottom" || old == "0") && (half.empty() || half == "bottom")
        && (old.empty() || old == "0") && slabPair(block,full,held);
}

// Isolated opt-in experiment. Enter only from a missing double, never from
// an arbitrary occupied cell. No second action survives this owning call.
void trialDoubleSlab(LocalPlayer& player, ProjectionTarget const& target,
                     PlacementContext const& context) {
    auto client = ll::service::getClientInstance();
    auto& state = placementState();
    auto const slot = player.getSelectedItemSlot();
    auto const cell = target.cell;
    auto const floor = neighborOf(cell,0);
    if (!client || slot < 0 || slot >= kHotbarSlots || !target.block
        || !isDoubleSlab(*target.block) || state.easyPlaceMaxPerTick() < 2
        || player.getPlayerGameType() != GameType::Survival
        || detail::qaNativeOnly() || detail::qaLegacyComparator()) return;
    auto& region = player.getDimensionBlockSource();
    auto const& support = region.getBlock(floor);
    auto const supportId = support.mNetworkId;
    auto const& first = player.getInventory().getItem(slot);
    auto const* single = stackBlock(first);
    if (!single || first.isNull() || swapCount(first) < 2 || isNonBuildingHotbarItem(first)
        || !slabPair(*single,*target.block,first) || !region.getBlock(cell).isAir()
        || !coverageFullSupport(support) || detail::isInteractivePlacementSupport(support)
        || !detail::isValidPlacementSupport(region,floor,*single)) return;
    auto const session = state.placementSessionEpoch(), input = state.manualInputEpoch();
    auto const* level = &player.getLevel();
    auto const dimension = player.getDimensionId();
    auto const runtime = static_cast<std::uint64_t>(player.getRuntimeID());
    auto const tick = level->getCurrentTick().tickID;
    auto const count = swapCount(first), identity = first.getIdAux();
    auto const net = swapNetIdentity(first);
    auto const data = swapUserData(first);
    auto const view = player.getViewVector(1.f);
    auto const range = player.getPickRange();
    auto const valid = [&] {
        if (client->getLocalPlayer()!=&player || !client->isInGameInputEnabled()
            || structure::isGuiVisible() || !state.enabled() || !state.easyMultiMode()
            || state.rangeEnabled() || state.manualMode() || state.placementSessionEpoch()!=session
            || state.manualInputEpoch()!=input || &player.getLevel()!=level
            || player.getDimensionId()!=dimension || static_cast<std::uint64_t>(player.getRuntimeID())!=runtime
            || level->getCurrentTick().tickID!=tick || player.getSelectedItemSlot()!=slot
            || player.getPlayerGameType()!=GameType::Survival || state.easyPlaceMaxPerTick()<2
            || detail::rotationPlacementBusy(player) || detail::nativeBuildBusy(player)
            || !gPendingBdsStops.empty() || state.pendingInventorySwap()
            || state.autoPlacementSuppressed(packBlockPos(cell),GetTickCount64())
            || legacySwapAccess(player)!=LegacySwapAccess::Available) return false;
        auto const ghost=projection::queryProjection(player,cell);
        auto const eye=player.getEyePos(), look=player.getViewVector(1.f);
        return ghost.block && coverageMatches(*target.block,*ghost.block)
            && eye.x==context.eye.x && eye.y==context.eye.y && eye.z==context.eye.z
            && look.x==view.x && look.y==view.y && look.z==view.z && range==player.getPickRange()
            && region.getBlock(floor).mNetworkId==supportId && region.getExtraBlock(floor).isAir()
            && region.getExtraBlock(cell).isAir();
    };
    if (!valid()) return;
    auto const& predicted = single->getBlockType().getPlacementBlock(
        player,cell,1,Vec3{.5f,1.f,.5f},first.getAuxValue());
    if (!verifiedBottomSlab(predicted,*target.block,first)) return;
    auto const use = [&](BlockPos at, float y, Block const& expected, int spent) {
        if (!valid()) return false;
        auto const& live=player.getInventory().getItem(slot);
        if (live.isNull() || stackBlock(live)!=single || live.getIdAux()!=identity
            || swapNetIdentity(live)!=net || swapUserData(live)!=data || swapCount(live)!=count-spent)
            return false;
        Vec3 const hit{cell.x+.5f,cell.y+y,cell.z+.5f};
        if (context.eye.y <= hit.y || !isWithinPlacementReach(context,hit)
            || !placementPathVisible(region,context.eye,hit,cell,at)) return false;
        auto const& current=region.getBlock(cell);
        if (spent==0 ? !current.isAir() : (!coverageMatches(predicted,current)
            || !verifiedBottomSlab(current,*target.block,live)
            || !detail::isValidPlacementSupport(region,cell,*single)
            || detail::isInteractivePlacementSupport(current))) return false;
        ProjectionTarget plan{cell,at,1,&expected,hit};
        auto const request=makeNativeBuildRequest(player,plan,slot,live);
        detail::NativeBuildResult result{};
        markPlaced(cell,GetTickCount64());
        state.noteHotbarSlotUsed(slot,GetTickCount64());
        if (!app::invokeNativeCallback([&] {
            result=detail::nativeBuildWithContext(player,request,false);
        },[](char const* reason) noexcept { app::reportNativeCallbackFailure("double slab",reason); })
            || !result.submitted || !result.verifiedPlace || !result.localApplied || !valid()
            || !coverageMatches(expected,region.getBlock(cell))) return false;
        auto const& after=player.getInventory().getItem(slot);
        return count==spent+1 ? after.isNull() : !after.isNull() && swapCount(after)==count-spent-1
            && after.getIdAux()==identity && swapNetIdentity(after)==net
            && stackBlock(after)==single && swapUserData(after)==data;
    };
    if (!use(floor,0.f,predicted,0)) return;
    if (use(cell,.5f,*target.block,1)) telemetry::count(telemetry::Event::NativeLocalConfirm);
}

#ifndef LHOLO_FIXTURE_NATIVE_SWAP
#include "place/FastPlacementTarget.inl"
#include "place/FastPlacementExecutor.inl"
#endif

void tickEasyPlaceImpl(
    LocalPlayer& activePlayer,
    detail::InventoryResumeTicket const* resumeTicket = nullptr
) {
    struct TickActiveGuard {
        bool previous;
        TickActiveGuard()
            : previous(gTickActive.exchange(true, std::memory_order_acq_rel)) {}
        ~TickActiveGuard() { gTickActive.store(previous, std::memory_order_release); }
    } tickActiveGuard;
    if (tickActiveGuard.previous) return;
    struct ZeroSwapTickScope {
        ZeroSwapTickScope(){detail::native_inventory_swap::awaitingPlace=false;detail::native_inventory_swap::placedSameTick=false;}
        ~ZeroSwapTickScope(){
            if(detail::native_inventory_swap::awaitingPlace) {
                LHolo::getInstance().getSelf().getLogger().debug("ZERO_SWAP sameTickPlaceSend={}",detail::native_inventory_swap::placedSameTick);
                detail::native_inventory_swap::awaitingPlace=false;
            }
        }
    } zeroSwapTickScope;
    struct TraceScope {
        std::uint64_t previous{tSwapTraceSerial};
        TraceScope() { tSwapTraceSerial = 0; }
        ~TraceScope() { tSwapTraceSerial = previous; }
    } traceScope;
    if (gGameTickThread.load(std::memory_order_acquire) == 0) {
        std::uint32_t expected = 0;
        (void)gGameTickThread.compare_exchange_strong(
            expected, GetCurrentThreadId(), std::memory_order_acq_rel,
            std::memory_order_acquire);
    }
    auto client = ll::service::getClientInstance();
    if (!client) {
        placementState().cancelManualPress();
        updateAimedProjectedBlockName(nullptr);
        return;
    }
    auto* player = &activePlayer;
    if (client->getLocalPlayer() != player) {
        placementState().cancelManualPress();
        updateAimedProjectedBlockName(nullptr);
        return;
    }
    auto const tickNow = GetTickCount64();
    // Finish prior vanilla action lifecycles even after the user closes the
    // placement UI or changes mode, provided the same local world is active.
    placementState().observePlacementTick(static_cast<std::uint64_t>(player->getLevel().getCurrentTick().tickID));
    flushPendingBdsUseStops(*player, client->getPacketSender());
    consumeBrokenProjectionCells(*player, tickNow);
    // Only act during gameplay: menus, pause screens and the LHolo GUI itself
    // disable in-game input.
    if (!client->isInGameInputEnabled() || structure::isGuiVisible()) {
        placementState().cancelManualPress();
        updateAimedProjectedBlockName(nullptr);
        return;
    }

    bool const placementActive = placementState().enabled()
        || placementState().manualMode()
        || placementState().rangeEnabled();
    bool const showProjectedBlockName = structure::shouldShowProjectedBlockName();
    // EasyMulti acts only while physical RMB is held. Once Praxis Flexible
    // admits a request, it owns the rest of that press; release rearms the
    // next press. Do not block inventory resume or material selection here for
    // LHolo-owned queues; the later dispatch guards keep their stack stable.
    bool const physicalRightButtonDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    placementState().observeEasyMultiPhysicalInput(physicalRightButtonDown);
#ifndef LHOLO_FIXTURE_NATIVE_SWAP
    if (!physicalRightButtonDown && placementState().easyMultiPlacementActive() && !fast::legacy())
        restoreFastHand(*player);
#endif
    if (placementState().easyMultiPlacementActive()
        && (!placementState().easyMultiInputActive(physicalRightButtonDown)
            || detail::externalRotationPlacementBusy(*player))) {
        updateAimedProjectedBlockName(nullptr);
        return;
    }
    if (!placementActive && !showProjectedBlockName) {
        updateAimedProjectedBlockName(nullptr);
        return;
    }
    // Ordinary Easy Place can confirm a backpack exchange from the target
    // after-image alone; the other routes keep the stricter two-slot proof.
    bool const ordinaryEasyAim = placementState().enabled()
        && !placementState().manualMode()
        && !placementState().rangeEnabled()
        && !placementState().easyMultiMode();
#ifndef LHOLO_FIXTURE_NATIVE_SWAP
    reconcileFastSwap();
#endif
    if (detail::native_inventory_swap::failed && placementActive) return;
    // A packet event that was coalesced from a non-simulation thread is
    // consumed at the first safe tick. A direct event calls this body with the
    // ticket already supplied. Both paths revalidate the live after-image.
    auto traceCandidate = placementState().inventoryResumeTicket();
    if (!traceCandidate) traceCandidate = placementState().aimSelection().swapTrace;
    std::optional<detail::InventoryResumeTicket> pendingResume;
    if (!resumeTicket) {
        if (auto const serial = placementState().takeInventoryResumeRequest(); serial) {
            auto const confirmed = confirmInventoryResume(*player, tickNow, serial);
            if (confirmed) {
                placementState().clearInventorySwap();
                pendingResume = *confirmed;
                resumeTicket = &*pendingResume;
            }
        }
    }
    struct ResumeActiveGuard {
        bool previous;
        explicit ResumeActiveGuard(bool active) : previous(tEventResumeActive) {
            if (active) tEventResumeActive = true;
        }
        ~ResumeActiveGuard() { tEventResumeActive = previous; }
    } resumeActiveGuard(resumeTicket != nullptr);
    if (resumeTicket && !ordinaryEasyAim) {
        telemetry::count(telemetry::Event::InventoryResumeCanceled);
        return;
    }
    // Settle a completed exchange here, before any aim/dispatch decision. The
    // receipt used to be reconciled only when another exchange was requested,
    // so a completed exchange whose stacks had since been used up or moved
    // still charged its 200 ms retry floor to the next material.
    if (placementState().pendingInventorySwap()) {
        (void)reconcilePendingInventorySwap(*player, tickNow, ordinaryEasyAim);
    }
    telemetry::ScopedTimer tickTimer(telemetry::Stage::Tick);
    if (placementActive) {
        telemetry::count(telemetry::Event::Tick);
        if (placementState().rangeEnabled()) telemetry::count(telemetry::Event::Range);
        else if (placementState().manualMode()) telemetry::count(telemetry::Event::Manual);
        else telemetry::count(telemetry::Event::Auto);
    }

    // Ray from the camera eye along the view direction against the projection.
    Vec3 origin = player->getEyePos();
    Vec3 const rawDir = player->getViewVector(1.0f);
    float const length = std::sqrt(rawDir.x * rawDir.x + rawDir.y * rawDir.y + rawDir.z * rawDir.z);
    if (length <= 0.0f) {
        updateAimedProjectedBlockName(nullptr);
        return;
    }
    Vec3 dir{rawDir.x / length, rawDir.y / length, rawDir.z / length};

    float pickRange = player->getPickRange();
    if (!projection::detail::checkedVoxelRayOrigin(
            {origin.x, origin.y, origin.z}, {dir.x, dir.y, dir.z}, pickRange)) {
        updateAimedProjectedBlockName(nullptr);
        return;
    }
    // Ordinary Easy Place is deliberately limited to the visible crosshair
    // target. Floor-band and hidden-column expansion belong exclusively to the
    // explicitly selected high-speed variant; a legacy max/depth value or an
    // enabled ordinary Easy Place must never re-open those scans.
    bool const multiPlacement = placementState().easyMultiMode()
        && !placementState().manualMode() && !placementState().rangeEnabled();
#ifndef LHOLO_FIXTURE_NATIVE_SWAP
    if (multiPlacement && !fast::legacy()) {
        if (fast::held()) runFastPlacement(*player);
        else updateAimedProjectedBlockName(nullptr);
        return;
    }
#endif
    bool const floorBandEnabled = multiPlacement;
    int const columnDepth = multiPlacement ? placementState().easyPlaceColumnDepth() : 1;
    // Only proven local failures on this view may be skipped before dispatch.
    std::vector<BlockPos> skippedCells;
    std::optional<ProjectionTarget> target;
    {
        telemetry::ScopedTimer rayTimer(telemetry::Stage::Ray);
        target = findProjectionTarget(*player, origin, dir, pickRange,
            columnDepth, floorBandEnabled, &skippedCells, false, multiPlacement);
    }
    updateAimedProjectedBlockName(
        showProjectedBlockName && target ? target->block : nullptr
    );
    // Re-ray and re-plan the CURRENT cell, never dispatch the captured cell.
    // A direct event may follow a same-material sweep only when that exact
    // receipt target is still the live hotbar match and ownership has not moved.
    // It cannot select an unrelated stack or start another exchange here.
    if (resumeTicket && (!target || !sameResumeAim(*resumeTicket, *target))) {
        bool sameMaterial = false;
        if (target && target->block) {
            auto const found = findItemSlot(*player, *target->block);
            sameMaterial = found.item && found.slot == resumeTicket->targetSlot
                && found.slot >= 0 && found.slot < kHotbarSlots
                && swapAux(*found.item) == resumeTicket->incomingAux
                && swapCount(*found.item) == resumeTicket->incomingCount;
        }
        telemetry::swapPhases().reason(resumeTicket->serial, sameMaterial
            ? telemetry::SwapReason::AimRetargeted : telemetry::SwapReason::AimMoved);
        if (!sameMaterial) {
            telemetry::count(telemetry::Event::ResumeStaleAim);
            telemetry::count(telemetry::Event::InventoryResumeCanceled);
            if (!pendingResume) return;
            resumeTicket = nullptr;
            tEventResumeActive = resumeActiveGuard.previous;
        }
    }
    // Associate only a validated continuation that still serves the live aim.
    // A retired coalesced ticket must not label an unrelated normal action.
    if (resumeTicket) {
        tSwapTraceSerial = resumeTicket->serial;
        traceCandidate = *resumeTicket;
    } else if (ordinaryEasyAim && traceCandidate && target
        && sameResumeAim(*traceCandidate, *target)
        && tickNow <= traceCandidate->expiresAt
        && traceCandidate->inputEpoch == placementState().manualInputEpoch()
        && traceCandidate->mode == static_cast<std::uint8_t>(placementState().placementMode())
        && traceCandidate->dimension == player->getDimensionId()
        && traceCandidate->playerRuntimeId == static_cast<std::uint64_t>(player->getRuntimeID())
        && traceCandidate->expectedSelectedSlot == player->getSelectedItemSlot()
        && !placementState().aimSelection().userOwned
        && exactResumeTarget(*player, traceCandidate->proof, tickNow)) {
        // Timing association only: ordinary fallback keeps its existing gates.
        tSwapTraceSerial = traceCandidate->serial;
        telemetry::swapPhases().mark(tSwapTraceSerial, telemetry::SwapPhase::Ready, tickNow);
    }
    if (!tSwapTraceSerial) {
        traceCandidate.reset();
        auto aim = placementState().aimSelection();
        aim.swapTrace.reset();
        placementState().setAimSelection(aim);
    }
    if (!placementActive) return;
    // Recheck every tick: switching to an exempt item while holding right-click
    // must cancel a queued/repeating LHolo action before any slot swap or send.
    if (placementState().manualMode() && isManualPlacementHeldItemAllowed(*player)) {
        placementState().cancelManualPress();
        return;
    }
    // While a projected rotated placement waits for real AuthInput, hold the
    // selected stack stable. A second Easy Place attempt may otherwise switch
    // slots and make the queued observer/piston fail validation before BDS.
    if (detail::rotationPlacementBusy(*player)
        || detail::nativeBuildBusy(*player)) {
        telemetry::swapPhases().reason(tSwapTraceSerial, telemetry::SwapReason::Busy);
        return;
    }
    // Preflight before switching where possible. Dispatch always uses a new
    // prediction from the selected stack, including after a delayed exchange.
    PlacementContext placementContext = makePlacementContext(origin, dir, pickRange);
    if (ordinaryEasyAim) {
        if (target) {
            auto const prepared = prepareOrdinaryAimSelection(*player, *target, tickNow,placementContext,rawDir);
            if (prepared == AimPrepare::Ready) {
                auto aim = placementState().aimSelection();
                if (!traceCandidate && tSwapTraceSerial) traceCandidate = aim.swapTrace;
                if (tSwapTraceSerial && traceCandidate) {
                    traceCandidate->aimCell = packBlockPos(target->cell);
                    traceCandidate->aimRuntimeId = target->block->mNetworkId;
                    traceCandidate->expectedSelectedSlot = player->getSelectedItemSlot();
                    aim.swapTrace = traceCandidate;
                } else aim.swapTrace.reset();
                placementState().setAimSelection(aim);
                telemetry::swapPhases().mark(tSwapTraceSerial, telemetry::SwapPhase::Selection, tickNow);
            }
            if (prepared == AimPrepare::TickConsumed) return;
        } else {
            // Losing the crosshair target ends the current aim acquisition.
            fast::easyFailure = 0;
            // A manual-slot override must not survive looking away and back;
            // a pending equipment announcement for an already selected stack
            // is kept until dispatch.
            auto aim = placementState().aimSelection();
            if (aim.observed || aim.userOwned) {
                aim.observed = false;
                aim.userOwned = false;
                placementState().setAimSelection(aim);
            }
        }
    }
    // Range placement scans everything within the configured radius.
    if (placementState().rangeEnabled()) {
        tickRangePlaceImpl(*player, placementContext, target ? &*target : nullptr);
        return;
    }

    // Single-crosshair placement: auto (霓ｻ譚ｾ謾ｾ鄂ｮ) or manual (謇句勘謾ｾ鄂ｮ), which are
    // mutually exclusive in the UI. Manual mode accepts the first block from
    // the press request, then repeats after the hold delay; the buildBlock hook
    // cancels vanilla placement so nothing is placed twice.
    bool const manualPlacement = placementState().manualMode();
    if (manualPlacement) {
        auto const nowManual = GetTickCount64();
        bool allowed = false;
        // First block of a press: place it even if the button was already
        // released (a quick tap), until the request goes stale.
        if (placementState().manualPlaceRequested()) {
            if (nowManual - placementState().manualPressAt() <= kManualRequestTimeoutMs) {
                allowed = true;
            } else {
                placementState().setManualPlaceRequested(false);
            }
        }
        // A held press admits each subsequent eligible action immediately;
        // same-cell locking and the native action owner prevent duplicate use.
        if (!allowed && placementState().manualHeld()) allowed = true;
        if (!allowed) {
            telemetry::count(telemetry::Event::ManualRepeatGate);
            return;
        }
    }
    if (!target) {
        telemetry::count(telemetry::Event::NoTarget);
        return;
    }

    // Recast the aimed ray after each accepted submission or local rejection.
    // Mixed full-block hotbar slots may switch within the SAME client tick via
    // ordered MobEquipment -> GameMode::buildBlock transmissions. A verified
    // first exchange can feed any existing route. Later placements must
    // still satisfy the active burst's route and ownership checks.
    // One legal native placement per tick/action for ordinary Easy Place and
    // Manual. Only the explicit high-speed variant may honor a larger cap.
    int const maxPerTick = manualPlacement ? 1
        : (multiPlacement ? placementState().easyPlaceMaxPerTick() : 1);
    int sentInTick = 0;
    // Only the explicit Creative multi burst uses non-consuming budgets.
    auto const burstGameType = player->getPlayerGameType();
    bool const creativeBurst = multiPlacement && burstGameType == GameType::Creative;
    // A native result plus exact local world readback permits a bounded
    // prediction chain; this is never a BDS acknowledgement.
    struct LocalSupportProof {
        BlockPos cell;
        unsigned int networkId;
        bool proven;
        bool independentOnly;
    };
    std::vector<LocalSupportProof> submittedCells;
    auto const burstSession = placementState().placementSessionEpoch();
    auto const burstInput = placementState().manualInputEpoch();
    auto* const burstLevel = &player->getLevel();
    auto const burstDimension = player->getDimensionId();
    auto const burstRuntime = static_cast<std::uint64_t>(player->getRuntimeID());
    int burstSlot = -1;
    int burstAux = -1;
    bool nativeBurst = false;
    bool verifiedBurst = true;
    bool expandedBurst = false;
    bool trackNativeIdentity = false;
    auto const burstTickId = static_cast<std::uint64_t>(player->getLevel().getCurrentTick().tickID);
    trackNativeIdentity = multiPlacement
        && detail::native_inventory_swap::nativeSwapEnabled(*player);
    // A second invocation of the tick hook may occur within the same genuine
    // simulation tick; no second invocation can reset the user's 1..4 cap.
    struct NativeTickBudget {
        std::uint64_t tick{}, session{}, runtime{};
        int dimension{};
        bool claimed{};
    };
    static thread_local NativeTickBudget nativeTickBudget;
    if (trackNativeIdentity) {
        if (nativeTickBudget.tick != burstTickId
            || nativeTickBudget.session != burstSession
            || nativeTickBudget.runtime != burstRuntime
            || nativeTickBudget.dimension != static_cast<int>(burstDimension)) {
            nativeTickBudget = {burstTickId,burstSession,burstRuntime,
                static_cast<int>(burstDimension),false};
        }
        // One owning invocation per genuine tick: a second invocation would
        // lose per-slot count generations or replay an ambiguous sender result.
        if (nativeTickBudget.claimed) return;
        nativeTickBudget.claimed = true;
    }
    // A slot that has submitted an action cannot be evicted during this burst:
    // its outgoing stack has an unresolved use/count budget. Each untouched
    // destination receives its own actual post-exchange generation.
    std::array<int,kHotbarSlots> countAtStart;
    std::array<int,kHotbarSlots> auxAtStart;
    std::array<int,kHotbarSlots> idAtStart;
    std::array<std::string,kHotbarSlots> dataAtStart{};
    std::array<int,kHotbarSlots> sentPerSlot{};
    std::array<bool,kInventorySlots> exchangedSource{};
    // Adopt each actual stack generation at first use or completed exchange.
    std::array<std::pair<int,int>,kHotbarSlots> arrivalNet{};
    std::array<std::uint32_t,kHotbarSlots> arrivalBlock{};
    int exchangeCount = 0;
    countAtStart.fill(-1);
    auxAtStart.fill(-1);
    idAtStart.fill(-1);
    // At most one rejection per DDA step plus the anchored strip/column.
    // Rejections never charge a placement, and no dispatch outcome retries.
    constexpr std::size_t maxRejected = 512 + 4;
    auto const skipLocal = [&] {
        if (!multiPlacement || skippedCells.size() >= maxRejected
            || std::find(skippedCells.begin(), skippedCells.end(), target->cell) != skippedCells.end())
            return false;
        skippedCells.push_back(target->cell);
        return true;
    };
    bool retrying = false;
    while (sentInTick < maxPerTick) {
        if (retrying || sentInTick) {
            // Packet sending can dispatch callbacks/reentrant state changes.
            // Never continue after the session/mode/input has been retired.
            if (!placementState().enabled() || placementState().manualMode()
                || placementState().rangeEnabled()
                || (multiPlacement && !placementState().easyMultiMode())
                || !client->isInGameInputEnabled()
                || structure::isGuiVisible() || client->getLocalPlayer() != player
                || placementState().placementSessionEpoch() != burstSession
                || placementState().manualInputEpoch() != burstInput
                || &player->getLevel() != burstLevel
                || player->getDimensionId() != burstDimension
                || static_cast<std::uint64_t>(player->getRuntimeID()) != burstRuntime) return;
            if (player->getPlayerGameType() != burstGameType
                || static_cast<std::uint64_t>(player->getLevel().getCurrentTick().tickID) != burstTickId) return;
            if (detail::rotationPlacementBusy(*player)
                || detail::nativeBuildBusy(*player)) return;
            for (auto const& proof : submittedCells)
                if ((proof.proven || proof.independentOnly) && player->getDimensionBlockSource().getBlock(proof.cell).mNetworkId
                    != proof.networkId) return; // local correction invalidates the chain
            if (detail::native_inventory_swap::failed
                || placementState().easyPlaceColumnDepth() != columnDepth) return;
            // A legacy connection-block burst cannot interleave hotbar items
            // or transaction families. Native full cubes can, after explicit
            // selected-equipment notifications and per-slot budgeting.
            if (sentInTick > 0 && !nativeBurst && player->getSelectedItemSlot() != burstSlot) return;
            // Follow a new view after a successful submission only.
            // A local failure cannot redirect a retry to another aim.
            auto const previousEye = origin;
            auto const previousDir = dir;
            auto const previousRange = pickRange;
            origin = player->getEyePos();
            Vec3 const liveView = player->getViewVector(1.0f);
            float const liveLength = std::sqrt(liveView.x * liveView.x
                + liveView.y * liveView.y + liveView.z * liveView.z);
            pickRange = player->getPickRange();
            if (!std::isfinite(liveLength) || liveLength <= 0.0f) return;
            dir = {liveView.x / liveLength, liveView.y / liveLength,
                liveView.z / liveLength};
            if (!projection::detail::checkedVoxelRayOrigin(
                    {origin.x, origin.y, origin.z},
                    {dir.x, dir.y, dir.z}, pickRange)) return;
            bool const moved = previousEye.x != origin.x || previousEye.y != origin.y
                || previousEye.z != origin.z || previousDir.x != dir.x || previousDir.y != dir.y
                || previousDir.z != dir.z || previousRange != pickRange;
            if (moved && retrying) return;
            if (moved) skippedCells.clear();
            placementContext = makePlacementContext(origin, dir, pickRange);
            target = findProjectionTarget(*player, origin, dir, pickRange,
                columnDepth, floorBandEnabled, &skippedCells, false, multiPlacement);
            if (!target) return;
        }

    retrying = true;
    // Skip cells placed a moment ago until the server applies them; new cells
    // place immediately.
    auto const now = GetTickCount64();
    if (!manualPlacement
        && placementState().autoPlacementSuppressionsActive(now)
        && placementState().autoPlacementSuppressed(packBlockPos(target->cell), now)) {
        telemetry::count(telemetry::Event::Suppressed);
        return;
    }
    if (recentlyPlaced(target->cell, now)) {
        telemetry::count(telemetry::Event::RecentCellLock);
        return;
    }

    if (multiPlacement && isDoubleSlab(*target->block) && slabTrialEnabled()) {
        if (!sentInTick && trackNativeIdentity) trialDoubleSlab(*player,*target,placementContext);
        return;
    }
    auto found = findItemSlot(*player, *target->block);
    if(found.slot>=0 && found.slot<kHotbarSlots)
        telemetry::count(telemetry::Event::InventorySwapResolved);
    if (found.slot < 0) {
        telemetry::count(telemetry::Event::NoMaterial);
        if (skipLocal()) continue;
        return;
    }
    // Only ordinary Easy uses aim pre-selection and target-only swap confirmation.
    bool const ordinaryEasy = !manualPlacement && !multiPlacement;
    // Round 8: the player deliberately changed the held slot after LHolo had
    // preselected the material for this same aimed cell. Never override that
    // input (and never swap inventory against it); a new aim target resumes
    // automatic selection.
    if (ordinaryEasy) {
        auto const aim = placementState().aimSelection();
        if (sameAimTarget(aim, *target) && aim.userOwned) return;
    }
    // Legacy connection bursts retain their original single-stack rule.
    bool simpleBurstTarget = isFastOpaquePlacementCandidate(*target->block)
        || detail::isVanillaConnectivityPlacementBlock(target->block->getTypeName());
    // Only a verified native sequence can transition to an explicit tail.
    bool const explicitTail = sentInTick > 0 && nativeBurst && verifiedBurst && trackNativeIdentity
        && coverageLegacy(target->block->getTypeName()) && gPendingBdsStops.empty()
        && !placementState().pendingInventorySwap() && legacySwapAccess(*player) == LegacySwapAccess::Available;
    bool const expandedTarget = multiPlacement && coverageExpansion(target->block->getTypeName());
    bool const deferRoute = !explicitTail && sentInTick > 0 && nativeBurst
        && !isFastOpaquePlacementCandidate(*target->block)
        && !expandedTarget
        && !target->block->getBlockType().isSlabBlock()
        && serializedState(*target->block, "pillar_axis").empty()
        && !(target->floorBand && target->block->getTypeName() == "minecraft:deepslate");
    // No conventional exchange may occur inside an already submitted burst.
    // The opt-in native route below has separate ownership and after-image proof.
    if (sentInTick>0 && !nativeBurst
        && !detail::burstCanContinue(
            sentInTick, found.slot==burstSlot,
            found.item->getIdAux()==burstAux, simpleBurstTarget, false)) return;
    bool nativeExchangeThisAction = false;
    auto access = LegacySwapAccess::Unsupported;
    if (multiPlacement && found.slot >= kHotbarSlots) {
        if (!found.item || found.slot >= kInventorySlots || swapCount(*found.item) <= 0
            || isNonBuildingHotbarItem(*found.item) || !gPendingBdsStops.empty()) return;
        access = legacySwapAccess(*player);
        if (access == LegacySwapAccess::Busy) return;
    }
    if (trackNativeIdentity && access == LegacySwapAccess::Available) {
        // Once a native request starts, even a refusal cannot fall through
        // into a second transaction. Only unsupported preflight can do so.
        if (exchangeCount >= maxPerTick || exchangedSource[found.slot]
            || (sentInTick > 0 && !nativeBurst)) return;
        if (gGameTickThread.load(std::memory_order_acquire) != GetCurrentThreadId()
            || !canSendAnotherInventorySwap(*player, now, false)
            || !gPendingBdsStops.empty() // unresolved legacy use owns its stack
            || detail::rotationPlacementBusy(*player)
            || detail::nativeBuildBusy(*player)) return;
        // Prefer a free slot; otherwise use an untouched occupied slot. Never
        // evict an unresolved stack use, even if the hotbar is completely full.
        int destination = -1;
        if (sentInTick == 0) destination = chooseHotbarSwapTarget(*player, false);
        else {
            auto& inv = player->getInventory();
            for (int slot = 0; slot < kHotbarSlots; ++slot)
                if (!sentPerSlot[slot] && !fast::locked(slot) && inv.getItem(slot).isNull()) { destination = slot; break; }
            if (destination < 0)
                for (int slot = 0; slot < kHotbarSlots; ++slot)
                    if (!sentPerSlot[slot] && !fast::locked(slot) && slot != player->getSelectedItemSlot()
                        && !isNonBuildingHotbarItem(inv.getItem(slot))) {
                        destination = slot; break;
                    }
        }
        if (destination < 0 || destination >= kHotbarSlots
            || sentPerSlot[destination]) return;
        auto const anchorBefore = target->rayAnchor;
        auto const cellBefore = target->cell;
        auto const blockBefore = target->block->mNetworkId;
        auto const source = found.slot;
        // The exchanged stack is named by its actual pre-mutation identity.
        // The source slot's image after the exchange belongs to the outgoing
        // stack, so it can never describe the arriving material.
        int const sourceId = found.item->getId();
        int const sourceAux = found.item->getAuxValue();
        int const sourceCount = swapCount(*found.item);
        auto const sourceData = swapUserData(*found.item);
        auto const selectedBefore = player->getSelectedItemSlot();
        if (!tryNativePredictedSwap(*player, source, destination)) return;
        ++exchangeCount;
        exchangedSource[source] = true;
        // No references into the inventory or a previous ray survive the
        // native legacy scope or any of its reentrant packet callbacks.
        if (client->getLocalPlayer() != player || !client->isInGameInputEnabled()
            || player->getSelectedItemSlot() != selectedBefore
            || structure::isGuiVisible() || !placementState().enabled()
            || !placementState().easyMultiMode() || placementState().manualMode()
            || placementState().rangeEnabled()
            || placementState().placementSessionEpoch() != burstSession
            || placementState().manualInputEpoch() != burstInput
            || &player->getLevel() != burstLevel
            || player->getDimensionId() != burstDimension
            || static_cast<std::uint64_t>(player->getRuntimeID()) != burstRuntime
            || detail::rotationPlacementBusy(*player)
            || detail::nativeBuildBusy(*player)) {
            detail::native_inventory_swap::failed = true;
            return;
        }
        // The completed native Legacy exchange reassigns the real slot
        // identity, including its net ID and block runtime ID; those are
        // adopted, never required to be unchanged. The arriving item type,
        // variant, count and user data must be the ones that were exchanged.
        auto const arrival = findItemSlot(*player, *target->block);
        if (arrival.slot != destination || !arrival.item
            || arrival.item->getId() != sourceId
            || arrival.item->getAuxValue() != sourceAux
            || swapCount(*arrival.item) <= 0
            || swapCount(*arrival.item) != sourceCount
            || swapUserData(*arrival.item) != sourceData) {
            detail::native_inventory_swap::failed = true;
            return;
        }
        // The burst may continue to spend the arriving stack under its own
        // budget, but a new material in this slot must not restart it.
        arrivalNet[destination] = swapNetIdentity(*arrival.item);
        arrivalBlock[destination] = swapBlockId(*arrival.item);
        countAtStart[destination] = swapCount(*arrival.item);
        auxAtStart[destination] = arrival.item->getIdAux();
        idAtStart[destination] = arrival.item->getId();
        dataAtStart[destination] = swapUserData(*arrival.item);
        auto const freshEye = player->getEyePos();
        auto const freshView = player->getViewVector(1.0f);
        auto const freshRange = player->getPickRange();
        float const freshLength = std::sqrt(freshView.x * freshView.x
            + freshView.y * freshView.y + freshView.z * freshView.z);
        if (!std::isfinite(freshLength) || freshLength <= 0.0f) return;
        Vec3 const freshDir{freshView.x / freshLength, freshView.y / freshLength,
            freshView.z / freshLength};
        if (!projection::detail::checkedVoxelRayOrigin(
                {freshEye.x, freshEye.y, freshEye.z},
                {freshDir.x, freshDir.y, freshDir.z}, freshRange)) return;
        origin = freshEye;
        dir = freshDir;
        pickRange = freshRange;
        placementContext = makePlacementContext(origin, dir, pickRange);
        target = findProjectionTarget(*player, origin, dir, pickRange,
            columnDepth, floorBandEnabled, &skippedCells, false, multiPlacement);
        if (!target || target->cell != cellBefore || target->rayAnchor != anchorBefore
            || target->block->mNetworkId != blockBefore) return;
        // The plan and packet must name the arriving stack that actually sits
        // in the destination hotbar slot now: a hotbar result from the real
        // post-exchange inventory, exactly as the ordinary path derives it.
        found = findItemSlot(*player, *target->block);
        if (found.slot != destination || !found.item) {
            detail::native_inventory_swap::failed = true;
            return;
        }
        nativeExchangeThisAction = true;
    }
    // R19: start the server-synchronized inventory exchange at the FIRST
    // eligible aimed game tick. The old path spent time on full native-facing
    // planning first, then swapped, discarded the plan and waited another
    // tick to try again. With a backpack source we cannot place until the
    // net-ID exchange is visible locally, so initiate it before orientation
    // probes. Never double-use/shortcut server inventory authority.
    if (found.slot >= kHotbarSlots) {
        if (sentInTick > 0) return; // never start a conventional swap mid-burst
        // Back off a rejected swap so it never retries more often than
        // kSwapRetryMs.
        if (!canSendAnotherInventorySwap(*player,now,ordinaryEasy)) {
            telemetry::count(telemetry::Event::InventorySwapBlocked);
            return;
        }
        // The server only accepts placements from a selected hotbar slot.
        // Swap the backpack item into a safe hotbar slot through a server-synced
        // NormalTransaction. Do not place in the same tick: the server's
        // item-stack-net bookkeeping lags the legacy swap, so an immediate
        // placement can be rejected and then re-throttled by the cell lock. The
        // next tick finds the item in the hotbar and places via the
        // single-packet fast path.
        auto& inventory = player->getInventory();
        int const hotbarSlot = chooseHotbarSwapTarget(*player,ordinaryEasy);
        if(hotbarSlot<0)return;
        auto const& toItem = inventory.getItem(hotbarSlot);
        auto const receipt=makeSwapReceipt(found.slot,hotbarSlot,*found.item,toItem,now);
        if (!sendInventorySwap(found.slot, hotbarSlot, *found.item, toItem)) return;
        auto const recorded=placementState().recordInventorySwap(receipt);
        armInventoryResume(*player,*target,recorded,ordinaryEasy);
        placementState().setNextSwapAt(recorded.retryAt);
        // Protect the destination slot from being the next eviction while the
        // exchange is in flight.
        placementState().noteHotbarSlotUsed(hotbarSlot,now);
        preselectPendingEmptyHotbarSlot(*player,hotbarSlot);
        telemetry::count(telemetry::Event::SwapRequested);
        return;
    }
    if (deferRoute) return;
    // Re-evaluate orientation and changed support state on every eligible
    // action; prediction failures never create a time-based retry gate.
    // Directional native prediction may inspect the player's REAL selected
    // item, not just the passed aux. Predict with the projected material held;
    // otherwise an observer in a different hotbar slot can be rejected before
    // the later equipment switch ever runs. Only do this for rotation-search
    // families, not ordinary blocks (which keep their cheap planning path).
    int const originalSelectedSlot = player->getSelectedItemSlot();
    bool const selectedForPrediction = found.slot != originalSelectedSlot
        && detail::placementRotationSearch(target->block->getTypeName(),
            isTwoBlockDoor(*target->block)) != detail::PlacementRotationSearch::None;
    if (selectedForPrediction && !selectActualHotbarSlot(*player, found.slot)) {
        telemetry::count(telemetry::Event::SelectedSlotMismatch);
        return;
    }
    // Only send a placement whose full predicted state and official placement
    // checks match the projection, using the real stack's aux value. Capture
    // the aux used by the plan: a later same-slot replacement must not be sent
    // against a plan built for a different material variant.
    int const plannedAux = found.item->getAuxValue();
    int const plannedItemIdAux = found.item->getIdAux();
    int const plannedItemId = found.item->getId();
    int const plannedCount = swapCount(*found.item);
    auto const plannedNet = (multiPlacement || ordinaryEasy) ? swapNetIdentity(*found.item) : std::pair{0,0};
    bool const plannedCustom = hasPlacementData(*found.item);
    auto& region = player->getDimensionBlockSource();
    ProjectionTarget placement;
    auto const* placing = stackBlock(*found.item);
    bool const resolved = resolveOrientedPlacement(
        *player, region, placementContext, target->cell, *target->block,
        plannedAux, placing, placement
    );
    // Check deterministic support shortcuts too, before selecting equipment.
    // An invalid click is local. A change to the owner or stack is not.
    if (multiPlacement && (client->getLocalPlayer() != player
        || !placementState().easyMultiMode() || !placementState().enabled()
        || player->getSelectedItemSlot() != (selectedForPrediction ? found.slot : originalSelectedSlot)
        || placementState().placementSessionEpoch() != burstSession
        || placementState().manualInputEpoch() != burstInput
        || detail::rotationPlacementBusy(*player) || detail::nativeBuildBusy(*player))) return;
    if (multiPlacement) {
        auto const& live = player->getInventory().getItem(found.slot);
        if (live.isNull() || live.getId() != plannedItemId || live.getAuxValue() != plannedAux
            || swapCount(live) != plannedCount || swapNetIdentity(live) != plannedNet
            || stackBlock(live) != placing) return;
    }
    if (!resolved || (multiPlacement && target->rayAnchor
        && (!detail::placementSupportStillValid(region, placement.at, placement.face,
                placement.cell, placing ? *placing : *target->block)
            || !isWithinPlacementReach(placementContext, placement.clickPos)
            || !placementPathVisible(region, origin, placement.clickPos, placement.cell, placement.at)))) {
        // No placement was accepted; do not leave the user's item changed by
        // a speculative orientation probe. Revert via the verified inventory
        // selector (Player::setSelectedSlot can silently do nothing on 26.60).
        if (selectedForPrediction
            && !selectActualHotbarSlot(*player, originalSelectedSlot)) {
            telemetry::count(telemetry::Event::SelectedSlotMismatch);
            return;
        }
        telemetry::count(telemetry::Event::PlanRejected);
        if (ordinaryEasy) fast::reportEasy(fast::Stop::Prediction,now,placementState().aimSelection().targetFirstSeenAt);
        if(target->block->getTypeName().ends_with("_stairs"))
            telemetry::count(telemetry::Event::StairPlanRejected);
        if(detail::isVanillaConnectivityPlacementBlock(target->block->getTypeName()))
            telemetry::count(telemetry::Event::ConnectivityRejected);
        if (detail::qaNativeOnly() && !detail::qaLegacyComparator()) {
            if (placement.orientationClass == detail::NativeOrientationClass::MissingPredictor) {
                telemetry::count(telemetry::Event::OrientationMissingPredictor);
                if (telemetry::counters().allowPlanFailureLog(now)) {
                    LHolo::getInstance().getSelf().getLogger().info(
                        "NATIVE_QA_PLAN_FAIL cell=({},{},{}) block={} reason=missing-predictor",
                        target->cell.x, target->cell.y, target->cell.z,
                        target->block->getTypeName());
                }
            } else if (placement.orientationClass
                == detail::NativeOrientationClass::NoLegalCandidate) {
                telemetry::count(telemetry::Event::OrientationNoCandidate);
                if (telemetry::counters().allowPlanFailureLog(now)) {
                    LHolo::getInstance().getSelf().getLogger().info(
                        "NATIVE_QA_PLAN_FAIL cell=({},{},{}) block={} reason=no-legal-candidate",
                        target->cell.x, target->cell.y, target->cell.z,
                        target->block->getTypeName());
                }
            }
        }
        if (!nativeExchangeThisAction && skipLocal()) continue;
        return;
    }
    // Resolve builds a fresh ProjectionTarget; preserve the floor context
    // only after its full native placement-state prediction has succeeded.
    placement.floorBand = target->floorBand;
    // Resolve has rerun ordinary legality on the real local support. A prior
    // cell can support this action only if its native result and exact local
    // state were proven; independent existing supports remain unaffected.
    for (auto const& proof : submittedCells)
        if (proof.cell == placement.at
            && (!proof.proven || coverageConnection(placement.block->getTypeName()) || region.getBlock(placement.at).mNetworkId != proof.networkId)) return;
    if(detail::isVanillaConnectivityPlacementBlock(target->block->getTypeName()))
        telemetry::count(telemetry::Event::ConnectivityAccepted);
    telemetry::count(telemetry::Event::PlanAccepted);

    // One native build route for every assisted mode. placeBlock() makes the
    // same decision again immediately before dispatch; using the shared policy
    // here keeps the burst/slot bookkeeping aligned with the actual route.
    // A target that needs an exact click/rotation or an air mPos is an explicit
    // native use, not a buildBlock candidate.
    bool const qaNativeDispatch = detail::qaNativeOnly()
        && !detail::qaLegacyComparator();
    bool const nativeCandidate = qaNativeDispatch
        ? true
        : canNativeBuildBlock(
            *player, placement, found.slot, *found.item,
            found.slot >= 0 && found.slot < kHotbarSlots);
    // Native plans can join the burst. Explicit tails end it after one use.
    if (nativeCandidate) simpleBurstTarget = true;
    if (!nativeCandidate) {
        telemetry::count(telemetry::Event::CandidateLegacy);
        if (placement.at==placement.cell
            || region.getBlock(placement.at).isAir())
            telemetry::count(telemetry::Event::CandidateNoSupport);
        if (!isFastOpaquePlacementCandidate(*placement.block)) {
            telemetry::count(telemetry::Event::CandidateNonOpaque);
        }
    }
    if (sentInTick && nativeBurst && (expandedTarget || expandedBurst)
        && (!verifiedBurst || (!nativeCandidate && !explicitTail))) return;
    if (explicitTail) {
        if (nativeCandidate || sentPerSlot[found.slot]
            || !coveragePrediction(*player, placement, *found.item)) return;
        for (auto const& proof : submittedCells)
            if (proof.cell == placement.at || proof.cell == placement.cell) return;
    }
    if (sentInTick>0 && nativeBurst!=nativeCandidate && !explicitTail) return;
    if (sentInTick>0 && !nativeCandidate && !explicitTail
        && (found.slot!=burstSlot || found.item->getIdAux()!=burstAux)) return;
    auto const plannedSupportId = region.getBlock(placement.at).mNetworkId;
    auto const plannedGhostId = placement.block->mNetworkId;

    // Observe a starting quantity/identity for EACH hotbar stack. A stone ->
    // deepslate -> stone batch cannot spend the same 1-item stack twice.
    // Local inventory is never modified to simulate placement.
    if (countAtStart[found.slot]<0) {
        countAtStart[found.slot]=swapCount(*found.item);
        auxAtStart[found.slot]=found.item->getIdAux();
        if (multiPlacement) {
            arrivalNet[found.slot]=swapNetIdentity(*found.item);
            arrivalBlock[found.slot]=swapBlockId(*found.item);
            idAtStart[found.slot]=found.item->getId();
            dataAtStart[found.slot]=swapUserData(*found.item);
        }
    }
    // Item type, variant and serialized data are the identity a placement
    // can name. Net IDs are reassigned by a legitimate native exchange and
    // by the engine, so they are never compared across a swap; these two
    // checks only apply to slots the burst has already looked at.
    if (auxAtStart[found.slot]!=found.item->getIdAux()
        || (multiPlacement
            && (idAtStart[found.slot]!=found.item->getId()
                || arrivalNet[found.slot]!=swapNetIdentity(*found.item)
                || arrivalBlock[found.slot]!=swapBlockId(*found.item)
                || dataAtStart[found.slot]!=swapUserData(*found.item)))) {
        telemetry::count(telemetry::Event::AuxChanged);
        return;
    }
    int predictedCount=detail::burstPacketStackCount(
        countAtStart[found.slot],swapCount(*found.item),
        sentPerSlot[found.slot], creativeBurst);
    if (predictedCount==0) {
        telemetry::count(telemetry::Event::CountBudgetZero);
        return;
    }

    auto const aimState = ordinaryEasy
        ? placementState().aimSelection() : detail::AimSelectionState{};
    bool const aimEquipmentPending = ordinaryEasy && aimState.equipmentPending
        && aimState.selectedSlot == found.slot
        && aimState.selectedAux == found.item->getAuxValue();
    bool const notifyEquipment = player->getSelectedItemSlot()!=found.slot || selectedForPrediction
        || aimEquipmentPending || nativeExchangeThisAction;
    if (notifyEquipment) {
        // An oriented prediction may have selected the right stack already.
        // Still announce that pre-selection to BDS before any use packet.
        telemetry::count(telemetry::Event::SelectedSlotChanged);
        if (player->getSelectedItemSlot()!=found.slot
            && !selectActualHotbarSlot(*player,found.slot)) {
            telemetry::count(telemetry::Event::SelectedSlotMismatch);
            return;
        }
        // Keep manual, automatic and native paths server-synchronized. A
        // pending rotated transaction must not use a server-side stale slot.
        if (!sendEquipmentBeforeNativeBuild(*player,found.slot,*found.item)) {
            telemetry::count(telemetry::Event::EquipmentFailed);
            if (ordinaryEasy) fast::reportEasy(fast::Stop::Equipment,now,placementState().aimSelection().targetFirstSeenAt);
            return;
        }
        telemetry::count(telemetry::Event::EquipmentSent);
        if (client->getLocalPlayer()!=player
            || player->getSelectedItemSlot()!=found.slot) {
            telemetry::count(telemetry::Event::SelectedSlotMismatch);
            return;
        }
        if (ordinaryEasy) {
            // The dispatch path may have performed the selection when the aim
            // phase could not. Record it, so the next tick does not mistake
            // LHolo's own selection for deliberate player input.
            auto aim = placementState().aimSelection();
            if (sameAimTarget(aim, *target)) {
                aim.lastSelectedSlot = found.slot;
                placementState().setAimSelection(aim);
            }
            if (aimEquipmentPending) {
                // The local pre-selection is now announced to the server and
                // the selected-slot check above passed. The placement below
                // still carries the same slot and real item.
                auto announced = placementState().aimSelection();
                announced.equipmentPending = false;
                placementState().setAimSelection(announced);
                telemetry::count(telemetry::Event::AimEquipmentSynced);
            }
        }
        // Fast Easy keeps its existing one-tick equipment settle for the
        // nonnative fallback. Ordinary Easy Place must send in the SAME tick:
        // its transaction carries the slot/item and round 4's deferral only
        // added latency to every material switch.
        bool const deferLegacySlot = placement.requireNativeRotationSync
            || (!manualPlacement && placementState().easyMultiMode());
        // Only admission moves earlier. A queued action still needs genuine
        // orientation proof and, on interactive supports, a prior sneak input.
        if (!nativeCandidate && deferLegacySlot && !nativeExchangeThisAction && !explicitTail
            && !((multiPlacement || (ordinaryEasy && !plannedCustom)) && sentInTick == 0
                && placementState().placementSessionEpoch() == burstSession
                && placementState().manualInputEpoch() == burstInput
                && &player->getLevel() == burstLevel && player->getDimensionId() == burstDimension
                && region.getBlock(placement.at).mNetworkId == plannedSupportId
                && !detail::rotationPlacementBusy(*player) && !detail::nativeBuildBusy(*player)
                && currentInputPlan(
                *player, placement, player->getInventory().getItem(found.slot)))) {
            telemetry::count(telemetry::Event::LegacySlotDeferred);
            return;
        }
    }
    if (sentInTick>0 && placement.requireNativeRotationSync) return;

    // Round 8: a pre-selected slot may now span several ticks (send floor,
    // plan retry, equipment sync). Re-read the real inventory immediately
    // before dispatch, so a moved/replaced/consumed stack can never be named
    // by the placement packet.
    if (ordinaryEasy) {
        // A swap or equipment callback can change view, world or input.
        // A new tick will acquire the latest ray without replaying the old click.
        if (client->getLocalPlayer()!=player || !client->isInGameInputEnabled()
            || structure::isGuiVisible() || placementState().placementMode()!=PlacementMode::Easy
            || placementState().placementSessionEpoch()!=burstSession
            || placementState().manualInputEpoch()!=burstInput || &player->getLevel()!=burstLevel
            || player->getDimensionId()!=burstDimension || player->getPickRange()!=pickRange
            || static_cast<std::uint64_t>(player->getRuntimeID())!=burstRuntime) return;
        auto const eye=player->getEyePos(), view=player->getViewVector(1.f);
        if (eye.x!=origin.x || eye.y!=origin.y || eye.z!=origin.z
            || view.x!=rawDir.x || view.y!=rawDir.y || view.z!=rawDir.z) return;
        if (notifyEquipment) {
            auto current=findProjectionTarget(*player,origin,dir,pickRange);
            if (!current || !current->block || current->cell!=target->cell
                || current->block->mNetworkId!=plannedGhostId) return;
        }
        ItemFind const verified = findItemSlot(*player, *target->block);
        if (verified.slot != found.slot || !verified.item
            || verified.item->getAuxValue() != plannedAux
            || verified.item->getId() != plannedItemId
            || stackBlock(*verified.item) != placing
            || (notifyEquipment && (swapCount(*verified.item) != plannedCount
                || swapNetIdentity(*verified.item) != plannedNet
                || hasPlacementData(*verified.item) != plannedCustom))
            || player->getSelectedItemSlot() != found.slot) {
            telemetry::count(telemetry::Event::AimStackStale);
            placementState().clearAimSelection();
            return;
        }
        if (region.getBlock(placement.at).mNetworkId != plannedSupportId
            || detail::rotationPlacementBusy(*player) || detail::nativeBuildBusy(*player)) return;
        found = verified;
    }

    // Planning and equipment notification may invoke other inventory owners.
    // An event continuation must still hold the exact proven request stack.
    if (resumeTicket && (found.slot != resumeTicket->targetSlot
        || !exactResumeTarget(*player, resumeTicket->proof, GetTickCount64()))) {
        telemetry::count(telemetry::Event::AimStackStale);
        return;
    }
    if (!resumeTicket && tSwapTraceSerial && traceCandidate
        && (found.slot != traceCandidate->targetSlot
            || !exactResumeTarget(*player, traceCandidate->proof, GetTickCount64())))
        tSwapTraceSerial = 0; // Changed ordinary stack cannot inherit exact-proof timing.
    // Equipment notification can itself invoke callbacks that retire the
    // world, input or owner. Do not dispatch a second burst action against a
    // plan from before that callback (ordinary modes keep their old route).
    if (multiPlacement && (client->getLocalPlayer() != player
        || !client->isInGameInputEnabled() || structure::isGuiVisible()
        || !placementState().enabled() || !placementState().easyMultiMode()
        || placementState().manualMode() || placementState().rangeEnabled()
        || placementState().placementSessionEpoch() != burstSession
        || placementState().manualInputEpoch() != burstInput
        || &player->getLevel() != burstLevel
        || player->getDimensionId() != burstDimension
        || static_cast<std::uint64_t>(player->getRuntimeID()) != burstRuntime)) return;
    if (multiPlacement && (expandedTarget || sentInTick || notifyEquipment || !skippedCells.empty()
        || target->rayAnchor)) {
        // A reentrant equipment callback may register another native or
        // rotation owner after the earlier admission check.
        if (detail::rotationPlacementBusy(*player)
            || detail::nativeBuildBusy(*player)) return;
        // Equipment delivery may turn or move the player without retiring the
        // session. A plan made for the preceding ray must not be dispatched
        // after that callback; the next tick can acquire a fresh target.
        auto const liveEye = player->getEyePos();
        auto const liveView = player->getViewVector(1.0f);
        auto const liveRange = player->getPickRange();
        float const liveLength = std::sqrt(liveView.x * liveView.x
            + liveView.y * liveView.y + liveView.z * liveView.z);
        if (!std::isfinite(liveLength) || liveLength <= 0.0f
            || liveEye.x != origin.x || liveEye.y != origin.y || liveEye.z != origin.z
            || liveRange != pickRange
            || liveView.x / liveLength != dir.x
            || liveView.y / liveLength != dir.y
            || liveView.z / liveLength != dir.z) return;
        auto const dispatchTime = GetTickCount64();
        if (placementState().easyPlaceColumnDepth() != columnDepth
            || placementState().autoPlacementSuppressed(packBlockPos(placement.cell), dispatchTime)
            || detail::native_inventory_swap::failed
            || (nativeExchangeThisAction && (!gPendingBdsStops.empty()
                || placementState().pendingInventorySwap()))) return;
        if (target->rayAnchor && (notifyEquipment || *target->rayAnchor != placement.cell)) {
            // Recast after callbacks, including the original anchor and occluders.
            if (!isWithinPlacementReach(placementContext, placement.clickPos)
                || !placementPathVisible(region, origin, placement.clickPos, placement.cell, placement.at)) return;
            auto const current = findProjectionTarget(*player, origin, dir, pickRange,
                columnDepth, floorBandEnabled, &skippedCells, false, true);
            if (!current || current->cell != placement.cell
                || current->rayAnchor != target->rayAnchor
                || current->block->mNetworkId != plannedGhostId) return;
        }
        // The equipment callback can also replace or consume the selected
        // stack without changing its slot or owner. Re-read the actual item;
        // a pointer captured before that callback is not material proof.
        auto const verified = findItemSlot(*player, *target->block);
        auto liveGhost = projection::queryPlacementProjection(*player, placement.cell);
        if (target->rayAnchor && *target->rayAnchor != placement.cell && !placement.floorBand)
            liveGhost = projection::queryEasyPlaceColumnCell(*player, placement.cell);
        auto const& held = player->getInventory().getItem(found.slot);
        predictedCount = detail::burstPacketStackCount(countAtStart[found.slot],
            swapCount(held), sentPerSlot[found.slot], creativeBurst);
        for (auto const& proof : submittedCells)
            if ((proof.proven || proof.independentOnly) && region.getBlock(proof.cell).mNetworkId != proof.networkId) return;
        // Item type, variant and user data are the observable identity of
        // the held stack. A net/block runtime ID the engine reassigned is
        // adopted; requiring it unchanged rejected legitimate exchanges.
        auto const& liveCell = region.getBlock(placement.cell);
        bool const addingFace = !liveCell.isAir() && (canAddGlowLichenFace(liveCell, *placement.block)
            || (placement.at==placement.cell && slabMergeFace(liveCell,*placement.block)==placement.face));
        if (addingFace) liveGhost = projection::queryProjection(*player, placement.cell);
        if (!liveGhost.block || (!addingFace && (!liveGhost.missing || !liveCell.isAir()))
            || liveGhost.block->mNetworkId != plannedGhostId
            || region.getBlock(placement.at).mNetworkId != plannedSupportId
            || verified.slot != found.slot || !verified.item
            || player->getSelectedItemSlot() != found.slot
            || held.isNull() || held.getId() != plannedItemId
            || held.getAuxValue() != plannedAux
            || swapNetIdentity(held) != plannedNet
            || (multiPlacement
                && (held.getId() != idAtStart[found.slot]
                    || swapNetIdentity(held) != arrivalNet[found.slot]
                    || swapBlockId(held) != arrivalBlock[found.slot]
                    || swapUserData(held) != dataAtStart[found.slot]))
            || (nativeExchangeThisAction && swapCount(held) != countAtStart[found.slot])
            || predictedCount == 0) return;
        found = verified;
    }
    if (multiPlacement
        && static_cast<std::uint64_t>(player->getLevel().getCurrentTick().tickID)
            != burstTickId) return;
    // A reentrant mode change must never carry a Creative budget into Survival.
    if (multiPlacement && (client->getLocalPlayer() != player
        || player->getPlayerGameType() != burstGameType)) return;
    bool const protectedBurst = expandedBurst || (expandedTarget && nativeCandidate) || explicitTail;
    if (protectedBurst) {
        auto const& held = player->getInventory().getItem(found.slot);
        if (swapCount(held) != plannedCount || predictedCount != plannedCount
            || stackBlock(held) != placing || swapUserData(held) != dataAtStart[found.slot]
            || detail::rotationPlacementBusy(*player) || detail::nativeBuildBusy(*player)
            || placementState().pendingInventorySwap() || !gPendingBdsStops.empty()
            || legacySwapAccess(*player)==LegacySwapAccess::Busy
            || !coveragePrediction(*player,placement,held)) return;
        // Revalidate every previously consumed generation after equipment
        // callbacks. In particular A/B/A must not resurrect an exhausted A.
        for (int slot=0; slot<kHotbarSlots; ++slot) {
            if (!sentPerSlot[slot]) continue;
            auto const& previous=player->getInventory().getItem(slot);
            int const remaining=countAtStart[slot]-(creativeBurst ? 0 : sentPerSlot[slot]);
            if (!remaining ? !previous.isNull() : previous.isNull()
                || swapCount(previous)!=remaining || previous.getIdAux()!=auxAtStart[slot]
                || swapNetIdentity(previous)!=arrivalNet[slot] || swapBlockId(previous)!=arrivalBlock[slot]
                || swapUserData(previous)!=dataAtStart[slot]) return;
        }
    }
    if (placement.door) {
        auto snapshot = *placement.door;
        auto const upper = projection::queryPlacementProjection(*player,neighborOf(placement.cell,1));
        auto const time = GetTickCount64();
        if (!upper.missing || !upper.block || upper.block->mNetworkId != snapshot.upperId
            || !detail::captureDoorNeighbors(region,placement.cell,snapshot) || snapshot != *placement.door
            || placementState().recentPlacementActive(snapshot.upperKey,time)
            || placementState().autoPlacementSuppressed(snapshot.upperKey,time)
            || !placement.requireNativeRotationSync || sentInTick || predictedCount < 1
            || !gPendingBdsStops.empty() || placementState().pendingInventorySwap()
            || legacySwapAccess(*player)==LegacySwapAccess::Busy) return;
    }
    if (explicitTail && (legacySwapAccess(*player) != LegacySwapAccess::Available
        || !isWithinPlacementReach(placementContext, placement.clickPos)
        || !placementPathVisible(region, origin, placement.clickPos, placement.cell, placement.at))) return;
    ItemStack packetItem=*found.item;
    if (!nativeCandidate && sentPerSlot[found.slot]>0)
        setBurstPacketItemCount(packetItem,predictedCount);
    telemetry::count(telemetry::Event::BeforeDispatch);
    telemetry::swapPhases().mark(tSwapTraceSerial, telemetry::SwapPhase::Dispatch, GetTickCount64());
    bool verifiedPlace = false;
    auto const submit = placeBlock(*player, placement, found.slot, packetItem,
        multiPlacement && !detail::qaNativeOnly() && !detail::qaLegacyComparator()
            ? std::optional<bool>{nativeCandidate} : std::nullopt, &verifiedPlace);
    if (ordinaryEasy) {
        auto aim = placementState().aimSelection();
        aim.swapTrace.reset();
        placementState().setAimSelection(aim);
    }
    if (submit == detail::PlacementDispatchResult::Queued)
        telemetry::swapPhases().mark(tSwapTraceSerial, telemetry::SwapPhase::Queued, GetTickCount64());
    else if (submit == detail::PlacementDispatchResult::Rejected)
        telemetry::swapPhases().mark(tSwapTraceSerial, telemetry::SwapPhase::Rejected, GetTickCount64());
    if (resumeTicket) {
        // Sent is the existing pipeline result (native return/local apply/send
        // evidence or legacy sender submission), never server acceptance.
        telemetry::count(detail::isPlacementSent(submit)
            ? telemetry::Event::ResumeDispatchSent
            : submit == detail::PlacementDispatchResult::Queued
                ? telemetry::Event::ResumeDispatchQueued
                : telemetry::Event::ResumeDispatchRejected);
    }
    // Queued rotations will mark the cell only in the actual native
    // forwarding hook; the pending manual press remains open meanwhile.
    if (!detail::isPlacementSent(submit)) return;
    if (ordinaryEasy) fast::easyFailure = 0;
    markSubmittedPlacement(placement,now);
    // Reentrant native callbacks can change the world/owner before return.
    // Do not use the resulting local prediction unless the result was genuinely
    // successful AND the exact projected block is still present in this world.
    bool const chainProof = submit == detail::PlacementDispatchResult::NativeApplied
        && client->getLocalPlayer() == player
        && placementState().placementSessionEpoch() == burstSession
        && placementState().manualInputEpoch() == burstInput
        && &player->getLevel() == burstLevel
        && player->getDimensionId() == burstDimension
        && static_cast<std::uint64_t>(player->getRuntimeID()) == burstRuntime
        && region.getBlock(placement.cell).mNetworkId == plannedGhostId;
    bool const connection = multiPlacement && nativeCandidate
        && coverageConnection(placement.block->getTypeName());
    if (protectedBurst && nativeCandidate && (!verifiedPlace || (!chainProof && !connection))) return;
    if (connection && (submit != detail::PlacementDispatchResult::NativeApplied
        || client->getLocalPlayer() != player || &player->getLevel() != burstLevel
        || player->getDimensionId() != burstDimension
        || placementState().placementSessionEpoch() != burstSession
        || !coverageMatches(*placement.block, region.getBlock(placement.cell)))) return;
    if(chainProof) placementState().recordLocalPlacement(packBlockPos(placement.cell),now,burstTickId);
    submittedCells.push_back({placement.cell,
        connection ? region.getBlock(placement.cell).mNetworkId : plannedGhostId,
        chainProof && !connection, connection});
    placementState().noteHotbarSlotUsed(found.slot,now);
    if (ordinaryEasy) placementState().recordMaterialUse(plannedItemIdAux,now);
    if (sentInTick==0) nativeBurst=nativeCandidate;
    burstSlot=found.slot;
    burstAux=plannedItemIdAux;
    // Preserve the arrival baseline and every unresolved use of this slot.
    ++sentPerSlot[found.slot];
    if (nativeExchangeThisAction) {
        using namespace ::lholo::place::detail::native_inventory_swap;
        tNativeArrivalSlot = found.slot;
        tNativeArrivalCount = predictedCount;
        ++tNativePlaceCount;
    }
    ++sentInTick;
    retrying = false;
    if (sentInTick == 2) telemetry::count(telemetry::Event::BurstSecond);
    else if (sentInTick == 3) telemetry::count(telemetry::Event::BurstThird);
    else if (sentInTick == 4) telemetry::count(telemetry::Event::BurstFourth);
    // Manual repeat bookkeeping: record this placement and mark the current
    // press as having placed its first block (so holding then auto-repeats).
    placementState().setLastManualPlaceAt(now);
    placementState().setManualPlaceRequested(false);

    // Explicit tails cannot supply a local support or a consumption proof.
    if (placement.requireNativeRotationSync || !simpleBurstTarget || explicitTail) return;
    // A mixed-route tail is safe only after an unambiguous native chain
    // and the actual engine consumption of each selected stack.
    expandedBurst = expandedBurst || (expandedTarget && nativeCandidate);
    verifiedBurst = verifiedBurst && (chainProof || connection) && verifiedPlace && trackNativeIdentity
        && placementState().manualInputEpoch() == burstInput
        && static_cast<std::uint64_t>(player->getRuntimeID()) == burstRuntime
        && player->getSelectedItemSlot() == found.slot
        && region.getBlock(placement.at).mNetworkId == plannedSupportId;
    if (verifiedBurst) {
        auto const& after = player->getInventory().getItem(found.slot);
        int const remaining = plannedCount - (creativeBurst ? 0 : 1);
        verifiedBurst = remaining == 0 ? after.isNull()
            : !after.isNull() && swapCount(after) == remaining
                && swapNetIdentity(after) == plannedNet && after.getIdAux() == plannedItemIdAux
                && swapBlockId(after) == arrivalBlock[found.slot]
                && swapUserData(after) == dataAtStart[found.slot];
    }
    if (expandedBurst && !verifiedBurst) return;
    }
}

// Called by the existing post-origin InventorySlot/InventoryContent hooks.
// Only the player's own inventory can continue an ordinary-Easy exchange.
[[maybe_unused]] void handleInventoryResumeEvent(Player& player, int containerId, int slot) {
    if (containerId != static_cast<int>(ContainerID::Inventory)) return;
    // Disable/unload quiesces hooks before state is released. A callback already
    // inside origin() must not revive placement after that boundary.
    if (!placementRuntimeReady()) return;
    if (tEventResumeActive) return;
    auto const ticket = placementState().inventoryResumeTicket();
    if (!ticket || !ticket->ordinaryEasy) return;
    if (slot >= 0 && slot != ticket->sourceSlot && slot != ticket->targetSlot) return;
    telemetry::count(telemetry::Event::InventoryResumeAttempted);
    // Test the thread/reentrancy boundary BEFORE reading any client, player or
    // inventory state. A foreign callback may only publish copied request data.
    if (gTickActive.load(std::memory_order_acquire)
        || gGameTickThread.load(std::memory_order_acquire) != GetCurrentThreadId()) {
        (void)placementState().requestInventoryResume(ticket->serial);
        // An already coalesced duplicate must not retire the original ticket.
        telemetry::count(telemetry::Event::InventoryResumeFallback);
        return;
    }
    auto const now = GetTickCount64();
    auto const confirmed = confirmInventoryResume(player, now, ticket->serial);
    if (!confirmed) {
        telemetry::count(telemetry::Event::InventoryResumeFallback);
        return;
    }
    // The real after-image is present and the owner/mode/world still match.
    // Clear the receipt and its retry floor, then run the same ordinary-Easy
    // dispatch pipeline. It revalidates the current aim and every send gate.
    placementState().clearInventorySwap();
    tickEasyPlaceImpl(static_cast<LocalPlayer&>(player), &*confirmed);
    telemetry::observeInventoryResume(
        now >= confirmed->issuedAt ? now - confirmed->issuedAt : 0);
}

[[maybe_unused]] detail::NativeBuildResult executeNativeBuildRequestImpl(
    LocalPlayer& player,
    detail::NativeBuildRequest const& request
) {
    detail::NativeBuildResult rejected{};
    auto reject = [&](char const* reason) {
        telemetry::swapPhases().mark(request.inventorySwapSerial, telemetry::SwapPhase::Rejected, GetTickCount64());
        LHolo::getInstance().getSelf().getLogger().info(
            "NATIVE_QA_REJECT cell=({},{},{}) orientation={} reason={}",
            request.cellX, request.cellY, request.cellZ,
            detail::nativeOrientationClassName(request.orientation), reason);
        return rejected;
    };
    auto client = ll::service::getClientInstance();
    if (!client || client->getLocalPlayer() != &player
        || !client->isInGameInputEnabled() || structure::isGuiVisible()) {
        return reject("client-input");
    }
    auto& state = placementState();
    auto const now = GetTickCount64();
    if (request.inputEpoch != state.manualInputEpoch()
        || request.mode != static_cast<std::uint8_t>(state.placementMode())
        || request.dimension != static_cast<int>(player.getDimensionId())
        || (request.expiresAt && now > request.expiresAt)) {
        return reject("owner-epoch-cooldown");
    }
    if (request.mode == static_cast<std::uint8_t>(PlacementMode::EasyMulti)) {
        bool const physicalRightButtonDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        state.observeEasyMultiPhysicalInput(physicalRightButtonDown);
        if (!state.easyMultiInputActive(physicalRightButtonDown))
            return reject("easy-multi-input-released");
    }
    if (request.face >= 6 || request.slot < 0 || request.slot >= kHotbarSlots || fast::locked(request.slot))
        return reject("face-slot");
    if (player.getSelectedItemSlot() != request.slot) return reject("selected-slot");
    auto const& live = player.getInventory().getItem(request.slot);
    if (live.isNull() || live.getId() != request.itemId
        || live.getAuxValue() != request.itemAux || swapCount(live) <= 0) {
        return reject("selected-item");
    }
    BlockPos const cell{request.cellX, request.cellY, request.cellZ};
    BlockPos const support{request.supportX, request.supportY, request.supportZ};
    auto& region = player.getDimensionBlockSource();
    if (!region.getBlock(cell).isAir() || recentlyPlaced(cell, now)
        || !stackBlock(live)
        || !detail::isValidPlacementSupport(region, support, *stackBlock(live))
        || detail::isInteractivePlacementSupport(region.getBlock(support))
        || neighborOf(support, request.face) != cell
        || region.getBlock(support).mNetworkId != request.supportNetworkId) {
        return reject("target-support");
    }
    auto const ghost = projection::queryPlacementProjection(player, cell);
    if (!ghost.block || !ghost.missing
        || ghost.block->mNetworkId != request.ghostRuntimeId) {
        return reject("projection-ghost");
    }
    auto const eye = player.getEyePos();
    float const dx = request.clickX - eye.x;
    float const dy = request.clickY - eye.y;
    float const dz = request.clickZ - eye.z;
    float const pickRange = player.getPickRange();
    if (!std::isfinite(pickRange) || pickRange <= 0.0f
        || dx * dx + dy * dy + dz * dz > pickRange * pickRange) {
        return reject("reach");
    }
    Vec3 const click{request.clickX, request.clickY, request.clickZ};
    if (!placementPathVisible(region, eye, click, cell, support))
        return reject("visibility");
    if (request.rotationRequired
        && (request.orientation == detail::NativeOrientationClass::Unknown
            || request.orientation == detail::NativeOrientationClass::NoLegalCandidate
            || request.orientation == detail::NativeOrientationClass::MissingPredictor)) {
        return reject("rotation-class");
    }

    // One native action owns the engine at a time. A queued request that
    // arrives while another native call is executing is dropped, never
    // converted into a legacy use.
    static std::atomic_bool executing{};
    if (executing.exchange(true, std::memory_order_acq_rel)) return reject("native-busy");
    if (!claimOrdinaryPlacementAction(player)) {
        executing.store(false, std::memory_order_release);
        return reject("placement-tick-budget");
    }
    detail::NativeBuildResult result{};
    telemetry::swapPhases().mark(request.inventorySwapSerial, telemetry::SwapPhase::NativeAttempt, GetTickCount64());
    try {
        result = detail::nativeBuildWithContext(player, request,
            request.rotationRequired);
    } catch (...) {
        // A native call may have serialized a Place before throwing; the
        // result object is unavailable. Drop the execution guard first, even
        // if recording the uncertain-cell lock itself cannot allocate.
        executing.store(false, std::memory_order_release);
        markPlaced(cell,GetTickCount64());
        throw;
    }
    executing.store(false, std::memory_order_release);
    telemetry::recordNativeSwapResult(request.inventorySwapSerial, result.submitted,
        result.localApplied, result.sendObserved, GetTickCount64());

    telemetry::count(telemetry::Event::NativeAttempt);
    telemetry::count(result.submitted ? telemetry::Event::NativeReturnedTrue
                                      : telemetry::Event::NativeReturnedFalse);
    if (result.sendObserved) {
        telemetry::count(telemetry::Event::NativeSendObserved);
        telemetry::swapPhases().mark(request.inventorySwapSerial, telemetry::SwapPhase::Send, GetTickCount64());
    }
    if (result.localApplied && !result.submitted)
        telemetry::count(telemetry::Event::NativeLocalConfirm);
    if (!nativeBuildSucceeded(result)) {
        telemetry::count(telemetry::Event::NativeRejected);
        LHolo::getInstance().getSelf().getLogger().info(
            "NATIVE_QA_REJECT cell=({},{},{}) orientation={} reason=native-no-send",
            request.cellX, request.cellY, request.cellZ,
            detail::nativeOrientationClassName(request.orientation));
        return result;
    }
    markPlaced(cell, now);
    if(result.submitted && result.localApplied && result.sendObserved
        && ghost.block && region.getBlock(cell).mNetworkId==ghost.block->mNetworkId)
        state.recordLocalPlacement(packBlockPos(cell),now,
            static_cast<std::uint64_t>(player.getLevel().getCurrentTick().tickID));
    state.noteHotbarSlotUsed(request.slot, now);
    if (state.manualMode() && request.inputEpoch == state.manualInputEpoch()) {
        state.setLastManualPlaceAt(now);
        state.setManualPlaceRequested(false);
    }
    return result;
}

} // namespace

#ifndef LHOLO_FIXTURE_NATIVE_SWAP
bool fast::canRoute(LocalPlayer& p) {
    return gGameTickThread.load()==GetCurrentThreadId()
        && detail::native_inventory_swap::nativeSwapEnabled(p);
}

void fast::opportunity(LocalPlayer& p, NaturalUse* use) {
    if (gGameTickThread.load()==GetCurrentThreadId() && !gTickActive.load()) runFastPlacement(p,use);
}
#endif
namespace detail {
namespace native_inventory_swap {
// Production native Legacy exchange is restricted to the local player,
// supported game modes and an installed send-observation hook. No QA file
// or environment setting is required. Unsupported contexts keep the normal path.
bool nativeSwapEnabled(Player& player) {
    auto client = ll::service::getClientInstance();
    return eligible(client && client->getLocalPlayer() == &player,
        player.getPlayerGameType() == GameType::Survival || player.getPlayerGameType() == GameType::Creative,
        nativeSwapSenderReady(),
        gGameTickThread.load(std::memory_order_acquire) == GetCurrentThreadId());
}
} // namespace native_inventory_swap

bool queuedPlacementPathVisible(LocalPlayer& player, BlockPos const& cell,
    BlockPos const& support, Vec3 const& relative) {
    Vec3 const click{static_cast<float>(support.x)+relative.x,static_cast<float>(support.y)+relative.y,
        static_cast<float>(support.z)+relative.z};
    return placementPathVisible(player.getDimensionBlockSource(),player.getEyePos(),click,cell,support);
}

bool queuedPredictionMatches(LocalPlayer& player, BlockPos const& cell, Block const& ghost,
    ItemStack const& item, uchar face, Vec3 const& relative, float pitch, float yaw) {
    // Replay the exact selected hit under its planned facing. A new planner
    // search could succeed with a different face and certify a stale packet.
    Block const* upper=nullptr;
    if (isTwoBlockDoor(ghost)) {
        auto& region=player.getDimensionBlockSource();
        auto const above=neighborOf(cell,static_cast<uchar>(Facing::Name::Up));
        if (!region.getBlock(above).isAir() || !ghost.getBlockType().mayPlace(region,cell)) return false;
        auto const projected=projection::queryPlacementProjection(player,above);
        if (projected.missing && projected.block && projected.block->getTypeName()==ghost.getTypeName()
            && serializedState(*projected.block,"upper_block_bit")=="1") upper=projected.block;
    }
    if (deterministicSupportDirection(ghost)) return true;
    auto const* source=stackBlock(item);
    ScopedPlacementRotation rotation(const_cast<Vec2&>(player.getRotation()),pitch,yaw);
    auto const& predicted=(source ? *source : ghost).getBlockType().getPlacementBlock(
        player,cell,face,relative,item.getAuxValue());
    return placementPredictionMatches(predicted,ghost,upper);
}

ManualTargetStatus manualTargetStatusUnderCrosshair(Player& localPlayer) {
    // Called only after isLocalManualBuild verifies the GameMode's receiver.
    // Borrow that receiver for its own callback instead of looking up another
    // player whose lifetime is unrelated to the current invocation.
    auto* player = &static_cast<LocalPlayer&>(localPlayer);
    Vec3 const eye = player->getEyePos();
    Vec3 const rawDir = player->getViewVector(1.0f);
    float const length = std::sqrt(rawDir.x * rawDir.x + rawDir.y * rawDir.y + rawDir.z * rawDir.z);
    if (length <= 0.0f) return ManualTargetStatus::None;
    Vec3 const dir{rawDir.x / length, rawDir.y / length, rawDir.z / length};
    auto const target = findProjectionTarget(*player, eye, dir, player->getPickRange());
    if (!target) return ManualTargetStatus::None;
    return findItemSlot(*player, *target->block).slot >= 0
        ? ManualTargetStatus::Ready
        : ManualTargetStatus::MissingMaterial;
}

bool shouldSuppressInteractivePlacementUse(Player& player, BlockPos const& support, unsigned face) {
    auto const& state=placementState();
    if ((!state.enabled() && !state.manualMode() && !state.rangeEnabled())
        || detail::nativeDispatchInProgress() || face>=6
        || structure::isGuiVisible()) return false;
    auto& local=static_cast<LocalPlayer&>(player);
    auto& region=local.getDimensionBlockSource();
    if (!detail::isInteractivePlacementSupport(region.getBlock(support))) return false;
    if (state.manualMode() && isManualPlacementHeldItemAllowed(local)) return false;
    auto const epoch=state.manualInputEpoch();
    auto const eye=local.getEyePos(), raw=local.getViewVector(1.0f);
    float const length=std::sqrt(raw.x*raw.x+raw.y*raw.y+raw.z*raw.z);
    if (!(length>0.0f) || !std::isfinite(length)) return false;
    Vec3 const dir{raw.x/length,raw.y/length,raw.z/length};
    auto const target=findProjectionTarget(local,eye,dir,local.getPickRange());
    if (!target || !target->block || !placementSupportMapsToCell(support,face,target->cell))
        return false;
    auto const cell=target->cell;
    auto const now=GetTickCount64();
    if (recentlyPlaced(cell,now) || nativeBuildBusy(local)
        || (!state.manualMode() && state.autoPlacementSuppressed(packBlockPos(cell),now)))
        return false;
    auto const found=findItemSlot(local,*target->block);
    if (!found.item || found.slot<0 || !local.mInventory.get() || native_inventory_swap::failed) return false;
    if (found.slot>=kHotbarSlots && (!state.manualMode() || state.pendingInventorySwap()
        || now<state.nextSwapAt() || chooseHotbarSwapTarget(local,false)<0)) return false;
    auto const* placing=stackBlock(*found.item);
    if (!isValidPlacementSupport(region,support,placing ? *placing : *target->block)) return false;

    // Easy and Range own scheduling, selection and exchanges. Never infer a
    // click claim from a nearby candidate that their scheduler may skip.
    bool const queued=ownsQueuedPlacement(local,cell,target->block->mNetworkId);
    if (!queued && (!state.manualMode() || rotationPlacementBusy(local))) return false;
    if (queued && local.getSelectedItemSlot()!=found.slot) return false;
    if (state.rangeEnabled()) {
        auto const center=local.getPosition();
        double const dx=cell.x+.5-center.x,dy=cell.y+.5-center.y,dz=cell.z+.5-center.z;
        double const radius=state.radius();
        if (dx*dx+dy*dy+dz*dz>radius*radius) return false;
    }
    ProjectionTarget plan;
    if (!resolveOrientedPlacement(local,region,makePlacementContext(eye,dir,local.getPickRange()),
            cell,*target->block,found.item->getAuxValue(),placing,plan)
        || epoch!=state.manualInputEpoch()) return false;
    if (queued) return ownsQueuedPlacement(local,cell,target->block->mNetworkId);
    if (qaNativeOnly() && !qaLegacyComparator() && isInteractivePlacementSupport(region.getBlock(plan.at)))
        return false;
    return placementState().beginManualPress(now,epoch);
}

bool shouldSuppressRepeatedTrapdoorUse(Player& player, BlockPos const& pos, bool freshPress) {
    auto const& state=placementState();
    if(freshPress || !state.enabled() || detail::nativeDispatchInProgress())return false;
    auto const& name=player.getDimensionBlockSource().getBlock(pos).getTypeName();
    return detail::suppressRepeatedTrapdoorUse(true,freshPress,false,
        state.recentPlacementActive(packBlockPos(pos),GetTickCount64()),name);
}

void tickEasyPlace(LocalPlayer& player) {
    tickEasyPlaceImpl(player);
}

void notifyInventorySlotApplied(int containerId, int slot) noexcept {

    try {
        app::hook_lifecycle::DetourGuard guard;
        if (containerId != static_cast<int>(ContainerID::Inventory)) return;
        if (!guard || !app::hook_lifecycle::isRunning()) {
            telemetry::count(telemetry::Event::ResumeLifecycleStopped);
            return;
        }
        if (!placementRuntimeReady()) {
            telemetry::count(telemetry::Event::ResumeRuntimeUnavailable);
            return;
        }
        if (tEventResumeActive) {
            telemetry::count(telemetry::Event::ResumeReentrant);
            return;
        }
#ifndef LHOLO_FIXTURE_NATIVE_SWAP
        // Only a complete InventoryContent applied by origin can resolve
        // both legs of an ambiguous fast swap. Never retry it here.
        if (slot<0) ++fast::inventorySync;
        else if(slot<9) ++fast::slotUpdates[slot];
#endif
        auto const ticket = placementState().inventoryResumeTicket();
        if (!ticket || !ticket->ordinaryEasy
            || (slot >= 0 && slot != ticket->sourceSlot && slot != ticket->targetSlot)) return;
        telemetry::swapPhases().mark(ticket->serial, telemetry::SwapPhase::Notification, GetTickCount64());
        bool const tickActive = gTickActive.load(std::memory_order_acquire);
        bool const foreignThread = gGameTickThread.load(std::memory_order_acquire)
            != GetCurrentThreadId();
        if (tickActive || foreignThread) {
            telemetry::count(telemetry::Event::InventoryResumeAttempted);
            if (tickActive) telemetry::count(telemetry::Event::ResumeReentrant);
            if (foreignThread) telemetry::count(telemetry::Event::ResumeForeignThread);
            if (!placementState().requestInventoryResume(ticket->serial))
                telemetry::count(telemetry::Event::ResumeDuplicate);
            telemetry::count(telemetry::Event::InventoryResumeFallback);
            return;
        }
        // Packet origin has returned, but it supplies no borrowed Player lifetime
        // or projection-resource lease. Acquire both here on the observed game
        // thread; never retain an engine pointer across a deferred callback.
        auto resourceLease = resourcepacks::state().enter(resourcepacks::Role::Projection);
        if (!resourceLease) {
            telemetry::count(telemetry::Event::ResumeResourceUnavailable);
            return;
        }
        if (!placementRuntimeReady()) {
            telemetry::count(telemetry::Event::ResumeRuntimeUnavailable);
            return;
        }
        auto client = ll::service::getClientInstance();
        auto* player = client ? client->getLocalPlayer() : nullptr;
        if (player) handleInventoryResumeEvent(*player, containerId, slot);
    } catch (...) {
        // Packet callbacks must never propagate into the engine. The receipt
        // remains for the normal bounded tick reconciliation.
    }
}

// Read-only observation of what the burst produced. It never reports server
// acceptance; it only lets an offline fixture confirm which stack an
// accepted native write was authorized with.
int nativeBurstArrivalSlot() noexcept
{ return native_inventory_swap::tNativeArrivalSlot; }
int nativeBurstArrivalCount() noexcept
{ return native_inventory_swap::tNativeArrivalCount; }
int nativeBurstPlaceCount() noexcept
{ return native_inventory_swap::tNativePlaceCount; }

NativeBuildResult executeNativeBuildRequest(
    Player& player,
    NativeBuildRequest const& request
) noexcept {
    try {
        return executeNativeBuildRequestImpl(
            static_cast<LocalPlayer&>(player), request);
    } catch (...) {
        return {};
    }
}

// Read-only observation of what the burst produced. It never reports
// server acceptance; it only lets an offline fixture confirm which
// stack each accepted native write was authorized with.

} // namespace lholo::place::detail

std::optional<ProjectionPickTarget> visibleProjectionPickTarget(LocalPlayer& player) {
    auto client = ll::service::getClientInstance();
    if (!client || client->getLocalPlayer() != &player) return std::nullopt;
    // Creative is the only mode that may create/select an item from a ghost.
    // Survival/adventure must keep vanilla's real-block/inventory behavior.
    if (player.getPlayerGameType() != GameType::Creative) return std::nullopt;
    if (!client->isInGameInputEnabled()) return std::nullopt;

    Vec3 const origin = player.getEyePos();
    Vec3 const rawDir = player.getViewVector(1.0f);
    float const length = std::sqrt(
        rawDir.x * rawDir.x + rawDir.y * rawDir.y + rawDir.z * rawDir.z);
    if (length <= 0.0f) return std::nullopt;
    Vec3 const dir{rawDir.x / length, rawDir.y / length, rawDir.z / length};
    float const pickRange = player.getPickRange();
    if (!projection::detail::checkedVoxelRayOrigin(
            {origin.x, origin.y, origin.z}, {dir.x, dir.y, dir.z}, pickRange)) {
        return std::nullopt;
    }
    // Pick mode fixes depth at one and disables the floor band: the result is
    // the first visible ghost under the ordinary crosshair, never a scanned
    // candidate. The ray itself enforces reach and real-block occlusion.
    auto const target = findProjectionTarget(
        player, origin, dir, pickRange, 1, false, nullptr, true);
    if (!target || !target->block) return std::nullopt;
    return ProjectionPickTarget{
        target->cell, target->face, target->clickPos, target->block};
}

} // namespace lholo::place
