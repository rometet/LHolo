#pragma once
#include <atomic>
#include <array>
#include <cstdint>
#include <tuple>

namespace lholo::place::fast {
inline std::atomic_int protectedSlots{};
inline bool locked(int slot) noexcept {
    return slot>=0 && slot<9 && (protectedSlots.load(std::memory_order_relaxed)&(1<<slot));
}
// Keep an already usable hand. Within a tier prefer more stock, ties stay stable.
inline bool preferStack(int candidate,int best) noexcept { return candidate>best; }

// The caller checks the hand first. Scan each tier separately, with mode-
// specific identity and placement checks. Never test a weaker candidate
// once a larger compatible stack is known.
template<class Count, class Accept>
int bestInTier(int begin, int end, int skip, Count count, Accept accept, bool largest=true) {
    int best=-1, amount=0;
    for (int slot=begin; slot<end; ++slot) {
        if (slot==skip) continue;
        int const size=count(slot);
        if (size<=amount || !accept(slot,best)) continue;
        if (!largest) return slot;
        best=slot;
        amount=size;
    }
    return best;
}

template<class Empty>
int emptySlot(int selected,Empty empty) {
    if (selected>=0 && selected<9 && !locked(selected) && empty(selected)) return selected;
    for (int slot=0;slot<9;++slot)
        if (slot!=selected && !locked(slot) && empty(slot)) return slot;
    return -1;
}

// Count material changes rather than blocks. A long wall of A must not
// displace B from the history when the player alternates between A and B.
struct MaterialHistory {
    std::array<int,8> items{};
    unsigned size{};
    std::uint64_t last{};
    void record(int item,std::uint64_t now) {
        if (now<last || now-last>3000) size=0;
        last=now;
        if (size && items[0]==item) return;
        if (size<items.size()) ++size;
        for (unsigned i=size-1;i>0;--i) items[i]=items[i-1];
        items[0]=item;
    }
    bool recurring(int item,std::uint64_t now) const {
        if (now<last || now-last>3000) return false;
        unsigned hits=0;
        for (unsigned i=0;i<size;++i)
            if (items[i]==item && ++hits==2) return true;
        return false;
    }
};

// Called only on a full bar. Keep the hand as a last resort. Preserve one
// accessible copy per material, then prefer cold, infrequently used stacks.
template<class Eligible,class Duplicate,class LastUsed>
int replacementSlot(int selected,Eligible eligible,Duplicate duplicate,LastUsed used) {
    int best=-1;
    bool redundant=false;
    for(int i=0;i<9;++i) {
        if(i==selected || locked(i) || !eligible(i)) continue;
        bool const copy=duplicate(i);
        if(best<0 || (copy!=redundant ? copy : used(i)<used(best))) {
            best=i;
            redundant=copy;
        }
    }
    if(best>=0) return best;
    return selected>=0 && selected<9 && !locked(selected) && eligible(selected) ? selected : -1;
}
}
