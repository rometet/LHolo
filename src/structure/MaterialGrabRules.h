#pragma once
// Pure and bounded material-grabbing rules. No game/packet ownership here.
#include "structure/MaterialList.h"
#include <optional>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
namespace lholo::structure::detail {
using MaterialGrabBudget = std::map<std::string, std::uint64_t>;
inline std::optional<int> availableMaterialCount(
    MaterialRequirement const& row,std::map<std::string,int> const& inventory,bool complete
) {
    if(!complete || row.itemId.empty()) return std::nullopt;
    auto const it=inventory.find(row.itemId);
    return it==inventory.end()?0:it->second;
}
inline MaterialGrabBudget computeGrabBudget(
    std::vector<MaterialRequirement> const& rows,
    std::map<std::string,int> const& inventory,
    bool countsComplete
) {
    MaterialGrabBudget budget;
    if (!countsComplete) return budget; // malformed shulker NBT: fail closed
    for (auto const& row : rows) {
        auto const need = row.progressKnown ? row.confirmedRemaining() : row.count;
        if (!row.autoGrab || row.itemId.empty() || need == 0
            || row.itemId == "minecraft:water" || row.itemId == "minecraft:lava") continue;
        auto& total=budget[row.itemId];
        auto const room=std::numeric_limits<std::uint64_t>::max()-total;
        total+=std::min(room,need);
    }
    for (auto it=budget.begin();it!=budget.end();) {
        auto const have=inventory.find(it->first);
        auto const carried=have==inventory.end()?0:std::max(0,have->second);
        if (it->second<=static_cast<std::uint64_t>(carried))
            it=budget.erase(it);
        else {
            it->second-=static_cast<std::uint64_t>(carried);
            ++it;
        }
    }
    return budget;
}
inline int grabAmountForSlot(MaterialGrabBudget const& budget,
    std::string_view itemId,int stackCount,int maxStack=64) {
    if(stackCount<=0 || maxStack<=0 || itemId.empty())return 0;
    auto it=budget.find(std::string{itemId});
    if(it==budget.end()) return 0;
    auto const cap=static_cast<std::uint64_t>(std::min(stackCount,maxStack));
    return static_cast<int>(std::min(cap,it->second));
}

inline bool plainGrabUserData(std::string_view data) {
    // Bedrock wire: int16 NBT marker, two uint32 empty restriction counts.
    return data.empty() || (data.size()==10 &&
        std::all_of(data.begin(),data.end(),[](char c){return c==0;}));
}
inline bool grabUserDataEquivalent(std::string_view a,std::string_view b) {
    return a==b || (plainGrabUserData(a) && plainGrabUserData(b));
}
// Every action owns a distinct source and destination until server confirmation.
struct GrabBatchSource {int slot{}; std::string itemId; int amount{}; int maxStack{64};};
struct GrabBatchDestination {
    int slot{}, count{}, capacity{};
    // Runtime verifies full descriptor identity and a positive server NetId.
    std::vector<int> compatibleSources;
};
struct GrabBatchMove {
    int sourceSlot{},destinationSlot{},amount{}; std::string itemId;
    int beforeCount{};
};
inline bool grabReceiptCountMatches(int before,int amount,int approved) noexcept {
    return before>=0 && before<=255 && amount>0 && amount<=255-before
        && approved==before+amount;
}
// A packet handler may only advance work owned by this simulation thread.
// Reentrant or incomplete responses stay on the normal tick path.
inline bool canContinueGrab(unsigned ownerThread,unsigned currentThread,
    bool busy,bool allReceiptsVerified) noexcept {
    return ownerThread!=0 && ownerThread==currentThread && !busy && allReceiptsVerified;
}
inline std::vector<GrabBatchMove> planGrabBatchWithMerges(
    MaterialGrabBudget remaining,
    std::vector<GrabBatchSource> const& sources,
    std::vector<GrabBatchDestination> const& destinations,
    std::size_t maxActions=36
) {
    std::vector<GrabBatchMove> result;
    maxActions=std::min<std::size_t>(maxActions,36);
    bool usedSource[108]{};
    bool usedDestination[36]{};
    // Reserve only the material being merged. Other items can use empty
    // destinations in this request, but no source or destination is reused.
    std::map<std::string,bool> deferNewStack;
    for(bool merge : {true,false}) {
        for(auto const& dest:destinations) {
            if(result.size()>=maxActions) return result;
            if(dest.slot<0 || dest.slot>=36 || usedDestination[dest.slot]
                || dest.count<0 || dest.capacity<=dest.count || dest.capacity>255
                || (dest.count>0)!=merge)continue;
            GrabBatchSource const* best=nullptr;
            int amount=0, room=0;
            for(auto const& source:sources) {
                if(source.slot<0 || source.slot>=108 || usedSource[source.slot]
                    || source.amount<=0 || source.itemId.empty()
                    || source.maxStack<=0 || source.maxStack>255)continue;
                // Keep the original material order when inventory space is
                // limited. Rank only sources of the same requested material.
                if(best && source.itemId!=best->itemId)continue;
                if(!merge && deferNewStack.contains(source.itemId))continue;
                if(merge && std::find(dest.compatibleSources.begin(),
                    dest.compatibleSources.end(),source.slot)==dest.compatibleSources.end())continue;
                int const capacity=std::min(dest.capacity,source.maxStack)-dest.count;
                int const take=grabAmountForSlot(remaining,source.itemId,source.amount,capacity);
                // Prefer the largest useful move. On ties consume a whole
                // source to avoid depending on an updated remainder NetId.
                if(!take || take<amount)continue;
                if(best && take==amount && (best->amount==amount || source.amount!=take))continue;
                best=&source;
                amount=take;
                room=capacity;
            }
            if(!best)continue;
            if(merge || amount<room)deferNewStack[best->itemId]=true;
            usedSource[best->slot]=true;
            usedDestination[dest.slot]=true;
            result.push_back({best->slot,dest.slot,amount,best->itemId,dest.count});
            remaining.at(best->itemId)-=static_cast<std::uint64_t>(amount);
        }
    }
    return result;
}
inline std::vector<GrabBatchMove> planGrabBatch(
    MaterialGrabBudget remaining,
    std::vector<GrabBatchSource> const& sources,
    std::vector<int> const& emptyDestinations,
    std::size_t maxActions=36
) {
    std::vector<GrabBatchDestination> destinations;
    for(int slot:emptyDestinations) destinations.push_back({slot,0,64,{}});
    return planGrabBatchWithMerges(std::move(remaining),sources,destinations,maxActions);
}
} // namespace lholo::structure::detail
