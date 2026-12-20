// LHolo - portable native build request / observation boundary.
//
// The request contains only plain values so the portable executor fixture can
// compile the production route bodies without Minecraft headers. The
// production context implementation converts it to BlockPos/Vec3/ItemStack
// types at the native boundary.

#pragma once

#include "place/NativePlacementQa.h"

#include <cstdint>

class Player;
class HitResult;

namespace lholo::place::detail {

struct NativeBuildRequest {
    int cellX{}, cellY{}, cellZ{};
    int supportX{}, supportY{}, supportZ{};
    float clickX{}, clickY{}, clickZ{};
    std::uint8_t face{};
    int slot{-1};
    int itemId{};
    int itemAux{};
    int itemCount{};
    int fastIdAux{};
    std::uint32_t ghostRuntimeId{};
    std::uint32_t supportNetworkId{};
    std::uint64_t cellKey{};
    std::uint64_t inputEpoch{};
    std::uint64_t ownerEpoch{};
    std::uint64_t worldGeneration{};
    std::uint64_t requestedAt{};
    std::uint64_t inventorySwapSerial{}; // local timing correlation only
    std::uint64_t expiresAt{};
    int dimension{};
    float pitch{};
    float yaw{};
    bool rotationRequired{};
    NativeOrientationClass orientation{NativeOrientationClass::Unknown};
    NativeRotationRoute route{NativeRotationRoute::FixedTwoPrime};
    std::uint8_t mode{};
};

// Fast-only observation spans selection through the native return.
struct FastSendTrace {
    std::uint64_t runtime{};
    int slot{-1}, item{}, count{};
    void const* equipment{};
    unsigned equips{}, normals{}, places{};
    bool conflict{};
    bool matchesEquipment(std::uint64_t actor,int inventorySlot,int selectedSlot,
                          bool inventory,int idAux,int size) const noexcept {
        return inventory && slot>=0 && actor==runtime && inventorySlot==slot
            && selectedSlot==slot && idAux==item && size==count && size>0;
    }
};
inline thread_local FastSendTrace* fastSend{};
template<class Id>
bool equipmentPacket(Id value) {
    if constexpr (requires { Id::PlayerEquipment; }) return value==Id::PlayerEquipment;
    return false;
}
template<class Tx>
bool fastItemMatches(Tx const& tx, NativeBuildRequest const& req) {
    if constexpr (requires { tx.mItem.get().getIdAux(); }) {
        auto const& item=tx.mItem.get();
        return item.getIdAux()==req.fastIdAux && item.mStackSize==req.itemCount;
    }
    return false;
}
struct NativeBuildResult {
    bool submitted{};     // GameMode::buildBlock return value
    bool sendObserved{};  // a Place transaction crossed the local sender
    bool localApplied{};   // the target cell was non-air immediately after
    bool verifiedPlace{};  // one matching Place returned from the sender
};

// Per-thread observation of the actual local Place packet. This is a send
// observation, never a server acknowledgement.
struct NativeSendObservation {
    unsigned placePackets{};
    NativeBuildRequest const* expected{};
    unsigned matchingReturns{};
    bool unrelatedUse{};

    bool matches(int x, int y, int z, int face, int slot, unsigned supportId,
                 float hx, float hy, float hz) const noexcept {
        return expected && x == expected->supportX && y == expected->supportY
            && z == expected->supportZ && face == expected->face && slot == expected->slot
            && supportId == expected->supportNetworkId
            && hx == expected->clickX - x && hy == expected->clickY - y && hz == expected->clickZ - z;
    }
    bool verified() const noexcept { return !unrelatedUse && placePackets == 1 && matchingReturns == 1; }
};

inline NativeSendObservation*& activeNativeSendObservation() noexcept {
    thread_local NativeSendObservation* value{};
    return value;
}

class NativeSendObservationScope {
public:
    explicit NativeSendObservationScope(NativeSendObservation& observation) noexcept
        : previous(activeNativeSendObservation()) {
        activeNativeSendObservation() = &observation;
    }
    ~NativeSendObservationScope() noexcept {
        activeNativeSendObservation() = previous;
    }
    NativeSendObservationScope(NativeSendObservationScope const&)            = delete;
    NativeSendObservationScope& operator=(NativeSendObservationScope const&) = delete;

private:
    NativeSendObservation* previous{};
};

inline void recordNativePlacePacket() noexcept {
    if (auto* observation = activeNativeSendObservation()) ++observation->placePackets;
}

// Implemented by NativeBuildContext.cpp in the product and by the portable
// fixture boundary in offline tests.
[[nodiscard]] NativeBuildResult nativeBuildWithContext(
    Player& player,
    NativeBuildRequest const& request,
    bool applyRotation
);

NativeBuildResult nativeBuildFromHit(Player&, NativeBuildRequest const&, HitResult const&);

// Implemented by PlacementExecutor.cpp. The delivery module calls this after a
// genuine native input has established the rotation context. It revalidates
// ownership, inventory, target, support and reach before the native call.
[[nodiscard]] NativeBuildResult executeNativeBuildRequest(
    Player& player,
    NativeBuildRequest const& request
) noexcept;

// Guarded by the delivery queue mutex. A delayed scheduled task may expire,
// but an executing native call owns the engine until it actually returns.
// Serial values are unique for the lifetime of the delivery hook.
struct NativeBuildOwner {
    enum class Phase { Idle, Scheduled, Executing };
    Phase phase{Phase::Idle};
    std::uint64_t serial{};
    std::uint64_t scheduledAt{};

    [[nodiscard]] bool busy(std::uint64_t now) noexcept {
        if (phase == Phase::Scheduled && now - scheduledAt > 1000) {
            phase = Phase::Idle;
        }
        return phase != Phase::Idle;
    }
    [[nodiscard]] bool schedule(std::uint64_t token, std::uint64_t now) noexcept {
        if (!token || busy(now)) return false;
        serial = token;
        scheduledAt = now;
        phase = Phase::Scheduled;
        return true;
    }
    [[nodiscard]] bool begin(std::uint64_t token, std::uint64_t now) noexcept {
        if (!busy(now) || phase != Phase::Scheduled || serial != token) return false;
        phase = Phase::Executing;
        return true;
    }
    void complete(std::uint64_t token) noexcept {
        if (phase != Phase::Idle && serial == token) phase = Phase::Idle;
    }
    void cancelScheduled() noexcept {
        if (phase == Phase::Scheduled) phase = Phase::Idle;
    }
};

// Even if a queued build is canceled, no legacy use is sent for it.
[[nodiscard]] bool queueNativeBuild(NativeBuildRequest request) noexcept;
[[nodiscard]] bool nativeBuildBusy(Player const& player) noexcept;
void cancelNativeBuild() noexcept;

} // namespace lholo::place::detail
