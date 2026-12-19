#pragma once

#include <cstdint>

namespace lholo::structure::detail {

struct MaterialGrabBlockPos {
    int x{}, y{}, z{};
    friend bool operator==(MaterialGrabBlockPos const&, MaterialGrabBlockPos const&) = default;
};

struct MaterialGrabTarget {
    MaterialGrabBlockPos primary{};
    MaterialGrabBlockPos doubleChestPartner{};
    bool hasDoubleChestPartner{};
    std::uint64_t actorRuntimeId{};
    std::uint64_t worldGeneration{};
    int dimension{};
};

struct ChestPairInfo {
    void const* actor{};
    void const* paired{};
    MaterialGrabBlockPos partner{};
    int direction{-1};
    bool lead{};
};

// Lookup only returns actors of the requested chest type at the queried position.
template<class Lookup>
MaterialGrabTarget makeGrabTarget(MaterialGrabTarget target, Lookup lookup) {
    target.hasDoubleChestPartner=false;
    auto const a=lookup(target.primary);
    if(!a.actor || !a.paired || a.actor==a.paired || a.direction<0 || a.direction>3)return target;
    auto const dx=std::int64_t(a.partner.x)-target.primary.x;
    auto const dz=std::int64_t(a.partner.z)-target.primary.z;
    if(a.partner.y!=target.primary.y || (a.direction%2
        ? dx!=0 || (dz!=1 && dz!=-1)
        : dz!=0 || (dx!=1 && dx!=-1)))return target;
    auto const b=lookup(a.partner);
    if(b.actor==a.paired && b.paired==a.actor && b.partner==target.primary
        && b.direction==a.direction && b.lead!=a.lead) {
        target.hasDoubleChestPartner=true;
        target.doubleChestPartner=a.partner;
    }
    return target;
}

inline bool materialGrabTargetContains(
    MaterialGrabTarget const& target, MaterialGrabBlockPos pos
) noexcept {
    return target.primary == pos
        || (target.hasDoubleChestPartner && target.doubleChestPartner == pos);
}

inline bool materialGrabTargetMatches(
    MaterialGrabTarget const& target,
    MaterialGrabBlockPos pos,
    std::uint64_t actorRuntimeId,
    std::uint64_t worldGeneration,
    int dimension
) noexcept {
    return target.actorRuntimeId == actorRuntimeId
        && target.worldGeneration == worldGeneration
        && target.dimension == dimension
        && materialGrabTargetContains(target, pos);
}

enum class MaterialGrabOpenDecision { Ignore, Reject, Accept };
struct MaterialGrabOpenContext {
    bool armed{};
    bool chordPressed{};
    bool withinTimeout{};
    bool containerPacket{};
    bool ownerMatches{};
    bool targetMatches{};
};
// Shared by the real ContainerOpen hook and offline packet-boundary tests.
// Ignore means no request was armed. Once armed, any failed condition is Reject
// so the request is retired and the ordinary GUI can proceed.
inline MaterialGrabOpenDecision decideMaterialGrabOpen(
    MaterialGrabOpenContext const& context
) noexcept {
    if (!context.armed) return MaterialGrabOpenDecision::Ignore;
    bool const accept = context.chordPressed && context.withinTimeout
        && context.containerPacket && context.ownerMatches && context.targetMatches;
    return accept ? MaterialGrabOpenDecision::Accept : MaterialGrabOpenDecision::Reject;
}

} // namespace lholo::structure::detail
