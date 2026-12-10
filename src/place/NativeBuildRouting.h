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

struct NativeBuildResult {
    bool submitted{};     // GameMode::buildBlock return value
    bool sendObserved{};  // a Place transaction crossed the local sender
    bool localApplied{};  // the target cell was non-air immediately after
};

// Per-thread observation of the actual local Place packet. This is a send
// observation, never a server acknowledgement.
struct NativeSendObservation {
    unsigned placePackets{};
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
