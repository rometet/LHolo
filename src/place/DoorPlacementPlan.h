#pragma once
#include <array>
#include <cstdint>

namespace lholo::place::detail {
struct DoorPlacementPlan {
    std::int64_t upperKey{};
    unsigned upperId{};
    std::array<unsigned,8> neighbors{};
    bool operator==(DoorPlacementPlan const&) const = default;
};

template<class Region, class Pos>
bool captureDoorNeighbors(Region& region, Pos lower, DoorPlacementPlan& plan) {
    unsigned i = 0;
    for (int height : {0,1}) {
        Pos center{lower.x,lower.y+height,lower.z};
        if (!region.getBlock(center).isAir() || !region.getExtraBlock(center).isAir()) return false;
        for (int sign : {-1,1}) {
            for (auto offset : {Pos{sign,0,0},Pos{0,0,sign}}) {
                Pos side{center.x+offset.x,center.y,center.z+offset.z};
                if (!region.getExtraBlock(side).isAir()) return false;
                plan.neighbors[i++] = region.getBlock(side).mNetworkId;
            }
        }
    }
    return true;
}
}
