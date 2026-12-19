#pragma once
#include "place/NativeInventorySwap.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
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
                  Owner, Equipment, Uncertain, Correction, Busy, Interaction, Count };
inline constexpr std::array reasons{"hit","support","projection","family","visited","material",
    "inventory","prediction","owner","equipment","uncertain","correction","busy","interaction"};
static_assert(reasons.size()==static_cast<unsigned>(Stop::Count));
inline std::atomic<Stop> lastStop{Stop::Hit};
inline std::atomic_bool hooksReady{};
inline std::atomic_bool building{};
inline std::atomic<U64> presses{};
inline std::atomic<U64>& inventorySync=detail::native_inventory_swap::inventorySync;
inline std::atomic_int restriction{}; // free, face, plane, column
inline std::atomic_bool retain{};
inline void release() noexcept { building=false; }
inline bool legacy() noexcept {
    static bool const value=[] {
#if defined(_WIN32)
        char* setting{};
        std::size_t length{};
        if(_dupenv_s(&setting,&length,"LHOLO_FAST_LEGACY")!=0)return false;
        bool const result=setting && std::string_view{setting}=="1";
        std::free(setting);
        return result;
#else
        char const* setting=std::getenv("LHOLO_FAST_LEGACY");
        return setting && std::string_view{setting}=="1";
#endif
    }();
    return value;
}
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
};

bool canRoute(LocalPlayer&);
void opportunity(LocalPlayer&,NaturalUse* use=nullptr);

struct Identity {
    void const *player{}, *level{}, *region{};
    U64 runtime{}, session{};
    int dimension{};
    bool operator==(Identity const&) const = default;
};

inline constexpr std::array<std::string_view,17> retainedDirectionStateKeys{
    "minecraft:cardinal_direction", "direction", "facing_direction",
    "minecraft:facing_direction", "orientation", "pillar_axis",
    "weirdo_direction", "upside_down_bit", "top_slot_bit",
    "minecraft:vertical_half", "torch_facing_direction",
    "ground_sign_direction", "rail_direction", "lever_direction",
    "attachment", "minecraft:block_face", "vertical_direction"
};

struct FirstClick {
    unsigned face;
    float x,y,z,yaw;
    int cx,cy,cz;
    std::string material;
    std::array<std::string,retainedDirectionStateKeys.size()> directionStates{};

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

template<class SerializedState>
bool retainedDirectionStatesMatch(FirstClick const& first, SerializedState&& serialized) {
    for(std::size_t index=0;index<retainedDirectionStateKeys.size();++index) {
        if(serialized(retainedDirectionStateKeys[index].data())!=first.directionStates[index])
            return false;
    }
    return true;
}

struct Session {
    Identity owner{};
    U64 tick{}, press{};
    bool active{};
    int pendingEquipment{-1};
    std::optional<FirstClick> first;
    int hand{-1};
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
    std::unordered_map<std::int64_t,Pending> uncertain;
    std::unordered_set<std::int64_t> thisTick;

    void enter(Identity id,U64 now,U64 gesture) {
        if (owner!=id) { *this={}; owner=id; }
        if (now!=tick) { tick=now; thisTick.clear(); }
        if (gesture!=press) { press=gesture; first.reset(); uncertain.clear(); hand=-1; }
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
        auto target=api.pick();
        if (!target) return api.reason;
        auto key=target->key;
        if (session.thisTick.contains(key)) return Stop::Visited;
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
        if (!session.first) {
            api.captureFirstClick(click,*target);
            session.first=std::move(click);
        }
    }
}
} // namespace lholo::place::fast
