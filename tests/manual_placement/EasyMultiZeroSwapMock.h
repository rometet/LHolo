#pragma once
// Explicit offline boundary double. This is NOT native legacy transaction,
// network acknowledgement, BDS acceptance, or real inventory consumption.
// The real tryNativePredictedSwap body is not linked here; this double supplies
// the same externally visible result: a completed exchange whose two actual
// slot after-images were matched, or a refusal before any slot was written.
LegacySwapAccess fixtureSwapAccess = LegacySwapAccess::Available;
LegacySwapAccess legacySwapAccess(LocalPlayer&) { return fixtureSwapAccess; }
bool fixtureNativeSwapReject{};
bool fixtureNativeSwapAmbiguous{};
// Deliberately supplied faults, all confined to the after-image rule the
// previously live-tested implementation used (matchesItem, count, user data
// and exactly one normal send):
// 1=no send, 2=extra/unrelated send, 3=arriving stack already consumed,
// 4=arriving stack carries different user data, 5=arriving stack replaced by
// a different item type.
int fixtureNativeSwapFault{};
int fixtureNativeSwapAttempts{};
std::vector<std::pair<int,int>> fixtureNativeSwapSlots;
// Supplied engine behaviour: the real legacy exchange/count reply hands the
// arriving stack a fresh net ID. The burst must adopt it, never require it.
bool fixtureNativeSwapReassignsNetId=true;
std::function<void()> fixtureDuringNativeSwap;
// A refusal before any slot is written: nothing was exchanged, so placement
// must stay usable afterwards.
bool tryNativePredictedSwap(LocalPlayer& player,int sourceSlot,int destinationSlot) {
    ++fixtureNativeSwapAttempts;
    fixtureNativeSwapSlots.emplace_back(sourceSlot,destinationSlot);
    namespace qa=detail::native_inventory_swap;
    qa::clearExchangeContext();
    // Refusal and slot validation happen before the mutation boundary.
    if (qa::failed || fixtureNativeSwapReject) return false;
    if (sourceSlot<9 || sourceSlot>=36 || destinationSlot<0 || destinationSlot>=9
        || player.inventory.items[sourceSlot].isNull()) return false;
    ItemStack const incoming=player.inventory.items[sourceSlot];
    ItemStack const outgoing=player.inventory.items[destinationSlot];
    qa::beginExchange(&player,static_cast<std::uint64_t>(player.getRuntimeID()),
        placementState().placementSessionEpoch(),
        qa::inventorySync.load(std::memory_order_acquire),
        sourceSlot,destinationSlot,player.getDimensionId());
    // Model reentry from the native legacy scope, after the exchange identity
    // exists and before its after-image can be validated by the caller.
    if (fixtureDuringNativeSwap) {
        auto callback=std::move(fixtureDuringNativeSwap);
        fixtureDuringNativeSwap=nullptr;
        callback();
    }
    if (fixtureNativeSwapAmbiguous) {
        std::swap(player.inventory.items[sourceSlot],player.inventory.items[destinationSlot]);
        qa::markFailed();
        return false;
    }
    std::swap(player.inventory.items[sourceSlot],player.inventory.items[destinationSlot]);
    if (fixtureNativeSwapFault==3) player.inventory.items[destinationSlot].count=0;
    if (fixtureNativeSwapFault==4) player.inventory.items[destinationSlot].userData="foreign-owner";
    if (fixtureNativeSwapFault==5) { ++player.inventory.items[destinationSlot].key;
        player.inventory.items[destinationSlot].aux=0; }
    if (fixtureNativeSwapReassignsNetId && fixtureNativeSwapFault<3) {
        // A real client legacy exchange assigns the moved stack a new net ID.
        ++player.inventory.items[destinationSlot].netId;
        ++player.inventory.items[sourceSlot].netId;
    }
    // Prior live-tested success contract: both actual slot after-images match
    // the exchanged stacks and exactly one NormalTransaction was observed.
    auto const same=[](ItemStack const& a,ItemStack const& b) {
        if (a.isNull()||b.isNull()) return a.isNull()&&b.isNull();
        return a.key==b.key && a.count==b.count && a.userData==b.userData;
    };
    detail::native_inventory_swap::normalSends=fixtureNativeSwapFault==1 ? 0U
        : fixtureNativeSwapFault==2 ? 2U : 1U;
    bool const image=same(player.inventory.items[sourceSlot],outgoing)
        && same(player.inventory.items[destinationSlot],incoming);
    if (!image || detail::native_inventory_swap::normalSends!=1) {
        qa::markFailed();
        return false;
    }
    detail::native_inventory_swap::awaitingPlace=true;
    return true;
}
