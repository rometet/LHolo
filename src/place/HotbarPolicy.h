#pragma once
#include <atomic>

namespace lholo::place::fast {
inline std::atomic_int protectedSlots{};
inline bool locked(int slot) noexcept {
    return slot>=0 && slot<9 && (protectedSlots.load(std::memory_order_relaxed)&(1<<slot));
}
// Keep an already usable hand. Within a tier prefer more stock, ties stay stable.
inline bool preferStack(int candidate,int best) noexcept { return candidate>best; }

// Called only on a full bar. Keep the hand as a last resort. Preserve one
// accessible copy of each material, then evict the least recently used slot.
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
