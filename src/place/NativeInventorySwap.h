#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

class Player;
namespace lholo::place::detail::native_inventory_swap {
// Pure admission contract, shared by production and offline policy checks.
[[nodiscard]] constexpr bool eligible(bool localPlayer,bool supportedMode,bool senderReady,bool gameThread) noexcept {
    return localPlayer && supportedMode && senderReady && gameThread;
}
[[nodiscard]] bool nativeSwapEnabled(Player& player);
inline thread_local bool capturing{};
inline thread_local unsigned normalSends{};
inline thread_local bool placedSameTick{};
inline thread_local bool awaitingPlace{};
// All placement routes share one ambiguous-exchange state. A complete
// InventoryContent application advances inventorySync; slot echoes and time do not.
inline std::atomic_bool contentHookReady{};
inline std::atomic<std::uint64_t> inventorySync{};
inline std::atomic<std::uint64_t> failedGeneration{};
inline std::atomic_bool failed{};
struct FailureRecord {
    void const* player{};
    std::uint64_t runtimeId{};
    std::uint64_t session{};
    std::uint64_t generation{};
    int sourceSlot{-1};
    int targetSlot{-1};
    int dimension{};
};
struct FailureSnapshot {
    bool pending{};
    FailureRecord record{};
};
inline std::mutex failureMutex;
inline FailureRecord failureRecord{};
inline thread_local FailureRecord currentExchange{};
inline thread_local bool currentExchangeActive{};

inline void beginExchange(
    void const* player,std::uint64_t runtimeId,std::uint64_t session,
    std::uint64_t generation,int sourceSlot,int targetSlot,int dimension
) noexcept {
    currentExchange={player,runtimeId,session,generation,sourceSlot,targetSlot,dimension};
    currentExchangeActive=true;
}
inline void clearExchangeContext() noexcept {
    currentExchange={};
    currentExchangeActive=false;
}
inline void markFailed() noexcept {
    if(!currentExchangeActive)return; // A pre-mutation refusal is not ambiguous.
    std::lock_guard lock(failureMutex);
    failureRecord=currentExchange;
    failedGeneration.store(currentExchange.generation,std::memory_order_release);
    failed.store(true,std::memory_order_release);
    // The snapshot owns the failure identity. Do not leave a successful or
    // failed exchange armed so an unrelated later return cannot reuse it.
    clearExchangeContext();
}

// Keeps the native exchange identity alive across the caller's post-swap
// validation. Any unfinished exit is ambiguous; only complete() records a
// fully validated exchange and clears the thread-local context.
class ExchangeValidation {
    bool armed_{};
public:
    ExchangeValidation()=default;
    ExchangeValidation(ExchangeValidation const&)=delete;
    ExchangeValidation& operator=(ExchangeValidation const&)=delete;
    ~ExchangeValidation() {
        if(armed_ && currentExchangeActive)markFailed();
    }
    void arm() noexcept { armed_=currentExchangeActive; }
    void complete() noexcept {
        if(!armed_)return;
        clearExchangeContext();
        armed_=false;
    }
};
inline void resetFailed(bool preserveCurrentExchange = false) noexcept {
    std::lock_guard lock(failureMutex);
    failureRecord={};
    failedGeneration.store(0,std::memory_order_release);
    failed.store(false,std::memory_order_release);
    // A world reset can reenter while the native exchange is still on this
    // stack. Keep its identity so the caller's post-swap validation can
    // record the ambiguous result instead of losing it during the reset.
    if(!preserveCurrentExchange)clearExchangeContext();
}
// Called only after origin. Validate the full image before taking the failure
// lock, since reading native stacks can reenter other hooks.
struct InventoryOwner {
    void const* player{};
    std::uint64_t runtimeId{}, session{};
    int dimension{};
    friend bool operator==(InventoryOwner const&,InventoryOwner const&)=default;
};
template<class Matches>
bool reconcileFailed(InventoryOwner before, InventoryOwner after, int size,
                     std::size_t received, Matches matches) {
    if(!before.player || before!=after || size!=36 || received!=36)return false;
    for(int i=0;i<size;++i)if(!matches(i))return false;
    std::lock_guard lock(failureMutex);
    auto const generation=inventorySync.fetch_add(1,std::memory_order_acq_rel)+1;
    auto const& f=failureRecord;
    if(failed.load(std::memory_order_acquire) && generation>f.generation
        && before==InventoryOwner{f.player,f.runtimeId,f.session,f.dimension}
        && f.sourceSlot>=0 && f.sourceSlot<size && f.targetSlot>=0 && f.targetSlot<size
        && f.sourceSlot!=f.targetSlot) {
        failureRecord={};
        failedGeneration.store(0,std::memory_order_release);
        failed.store(false,std::memory_order_release);
    }
    return true;
}
inline FailureSnapshot failureSnapshot() noexcept {
    std::lock_guard lock(failureMutex);
    return {failed.load(std::memory_order_acquire),failureRecord};
}
// Read-only burst observation: which stack an accepted native write used.
inline thread_local int tNativeArrivalSlot{-1};
inline thread_local int tNativeArrivalCount{};
inline thread_local int tNativePlaceCount{};
} // namespace lholo::place::detail::native_inventory_swap
