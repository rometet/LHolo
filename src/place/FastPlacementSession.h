#pragma once
#include "place/HotbarPolicy.h"
#include <array>
#include <atomic>
#include <functional>
#include <string>
#include <cstdint>
#include <optional>
#include <unordered_set>
#include <unordered_map>
#include <utility>

class BlockPos;
class LocalPlayer;

namespace lholo::place::fast {
using U64 = std::uint64_t;
enum class Stop { Hit, Support, Projection, Family, Visited, Material, Inventory, Prediction,
                  Owner, Equipment, Uncertain, Correction, Busy, Interaction, Budget, Locked, Count };
inline constexpr std::array reasons{"hit","support","projection","family","visited","material",
    "inventory","prediction","owner","equipment","uncertain","correction","busy","interaction","tick limit","protected slots"};
static_assert(reasons.size()==static_cast<unsigned>(Stop::Count));
inline std::atomic<Stop> lastStop{Stop::Hit};
inline std::atomic_bool restoreHand{}, failureHud{true}, autoLayer{};
// Publish the reason and expiry together: the HUD never reads game objects.
inline std::atomic<U64> failure{};
inline void report(Stop stop,U64 now,bool placed) noexcept {
    if (placed) failure=0;
    if (!failureHud || stop==Stop::Hit || stop==Stop::Projection || stop==Stop::Visited
        || stop==Stop::Busy || stop==Stop::Owner || stop==Stop::Budget || stop==Stop::Interaction) return;
    failure=((now+1600)<<8)|static_cast<unsigned>(stop);
}
inline std::optional<Stop> failureAt(U64 now) noexcept {
    auto const value=failure.load();
    if (!failureHud || now>=value>>8) return {};
    return static_cast<Stop>(value&255);
}
inline std::atomic_bool hooksReady{};
inline std::atomic_bool building{};
// building is the executable hold. pressOwned survives its release so a stale
// callback from the same logical press cannot become a new vanilla click.
inline std::atomic_bool pressOwned{};
inline std::atomic_bool physicalDown{};
inline std::atomic<U64> presses{};
inline std::atomic<U64> inventorySync{};
inline std::array<std::atomic<U64>,9> slotUpdates{};
inline std::atomic_int restriction{}; // free, face, plane, column
inline std::atomic_bool retain{};
inline void release() noexcept { building=false; }
inline void resetPress() noexcept {
    failure=0;
    building=false;
    pressOwned=false;
    physicalDown=false;
}
inline void observePhysicalInput(bool down) noexcept {
    bool const rising=down && !physicalDown.load(std::memory_order_acquire);
    physicalDown.store(down,std::memory_order_release);
    if (rising) {
        pressOwned=false;
        building=false;
    }
}
bool legacy() noexcept;
inline bool held() noexcept { return building.load(std::memory_order_acquire); }
struct NaturalUse {
    BlockPos const& at;
    unsigned face;
    bool start;
    std::function<bool()> invoke;
    bool nested{};
    // A standalone useItemOn has already borrowed an ItemStack. If auto-pick
    // changes it, let buildBlock acquire the current hand instead.
    int borrowedSlot{-1};
    bool rebuilt{}, submitted{}, passThrough{};
    // routeFast sets this only for the callback that admitted a new press.
    bool freshPress{};
    // Set only when the picker claims a target for this natural callback.
    bool claimed{};
};

bool canRoute(LocalPlayer&);
void opportunity(LocalPlayer&,NaturalUse* use=nullptr);

struct Identity {
    void const *player{}, *level{}, *region{};
    U64 runtime{}, session{};
    int dimension{};
    bool operator==(Identity const&) const = default;
};

struct FirstClick {
    unsigned face;
    float x,y,z,yaw;
    int cx,cy,cz;
    std::string material;

    bool allows(int mode,unsigned side,int a,int b,int c) const {
        bool xSame=cx==a,ySame=cy==b,zSame=cz==c;
        switch (mode) {
        case 1: return face==side;
        case 2: return face<2 ? ySame : face<4 ? zSame : xSame;
        case 3: return face<2 ? xSame && zSame : face<4 ? xSame && ySame : ySame && zSame;
        default: return true;
        }
    }
};
struct Session {
    Identity owner{};
    U64 tick{}, press{};
    bool active{};
    int pendingEquipment{-1};
    std::array<U64,9> lastUsed{};
    U64 useSequence{};
    // All tick, continue and natural callbacks share this ceiling, including
    // repeated presses and failed dispatches on the same game tick.
    static constexpr unsigned maxAttempts=16;
    unsigned attempts{};
    U64 inventoryRevision{};
    std::optional<FirstClick> first;
    int hand{-1};
    int originalHand{-1};
    // Preserve ambiguous sends across ticks until there is new evidence.
    struct Pending {
        std::int64_t key;
        unsigned support, before, ghost;
        int item,count;
        std::pair<int,int> generation;
        unsigned face;
        std::int64_t at;
        bool operator==(Pending const&) const = default;
    };
    struct Unconfirmed {
        Pending observed;
        int slot;
        U64 revision,tick;
        bool unspent;
    };
    std::unordered_map<std::int64_t,Unconfirmed> uncertain;
    std::unordered_set<std::int64_t> retried;
    U64 slowTick{};
    unsigned attemptLimit=maxAttempts;
    std::unordered_set<std::int64_t> thisTick;

    void enter(Identity id,U64 now,U64 gesture) {
        if (owner!=id) { *this={}; owner=id; }
        if (now!=tick) {
            tick=now; thisTick.clear(); attempts=0;
            // Recover over four simulation ticks after a delayed correction.
            attemptLimit=slowTick && now>=slowTick && now-slowTick<4
                ? 1u<<static_cast<unsigned>(now-slowTick) : maxAttempts;
        }
        auto const revision=inventorySync.load();
        if (inventoryRevision!=revision) { inventoryRevision=revision; uncertain.clear(); }
        if (gesture!=press) { press=gesture; first.reset(); uncertain.clear(); retried.clear(); hand=originalHand=-1; }
    }
};

enum class Result { Applied, NoProgress, Corrected, Armed };

// The original click and held callbacks share one ledger. Only destinations
// are reserved. A new clip can immediately hit the previous destination.
template<class Adapter>
Stop run(Session& session, Adapter& api) {
    if (session.active) return Stop::Busy;
    struct Guard { Session& s; ~Guard(){ s.active=false; } } guard{session};
    session.active=true;
    for (;;) {
        if (!api.owned()) return Stop::Owner;
        if (session.attempts>=session.attemptLimit) return Stop::Budget;
        auto target=api.pick();
        if (!target) return api.reason;
        auto key=target->key;
        if (session.thisTick.contains(key)) return Stop::Visited;
        ++session.attempts;
        if (!api.prepare(*target)) return api.reason;
        if (!api.owned()) return Stop::Owner;
        session.thisTick.insert(key);
        auto click=api.click(*target);
        auto result=api.place(*target);
        if (result==Result::Armed) {
            // startBuildBlock can just initialize the engine's build context.
            session.thisTick.erase(key);
            return Stop::Busy;
        }
        if (result!=Result::Applied)
            return result==Result::Corrected ? Stop::Correction : Stop::Uncertain;
        if (!session.first) session.first=std::move(click);
    }
}
} // namespace lholo::place::fast
