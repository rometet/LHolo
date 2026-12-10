#pragma once
#include "place/NativePlacementQa.h"
#include <cmath>
#include <cstdint>
#include <thread>

namespace lholo::place::detail {
// Millisecond request times can collide under a reentrant owner replacement.
// The queue's never-reused admission serial is the only request identity.
inline bool sameNativeBuildOwner(std::uint64_t copiedSerial,
    std::uint64_t currentSerial) noexcept {
    return copiedSerial != 0 && copiedSerial == currentSerial;
}

// Advance a queued native rotation only after this genuine input was forwarded.
// A proven older input replaces one redundant prime, never the current input.
inline bool nativeRotationReadyAfterForward(NativeRotationRoute route,
    unsigned& primes, bool& waitNextAuth, bool previouslyForwarded) noexcept {
    if (route == NativeRotationRoute::PostOrigin || route == NativeRotationRoute::Stable)
        return true;
    if (route == NativeRotationRoute::FixedTwoPrime)
        return previouslyForwarded || ++primes >= 2;
    if (previouslyForwarded || waitNextAuth) return true;
    waitNextAuth = true;
    return false;
}

// A normal forwarded input may carry an interaction/head/camera look that
// differs from its body rotation. Such an input cannot replace a full native
// synchronization prime, which forwards all of these fields coherently.
inline bool coherentForwardedLook(float pitch, float yaw, float interactPitch,
    float interactYaw, float headYaw, float cameraX, float cameraY,
    float cameraZ) noexcept {
    if (!std::isfinite(pitch) || !std::isfinite(yaw)
        || !std::isfinite(interactPitch) || !std::isfinite(interactYaw)
        || !std::isfinite(headYaw) || !std::isfinite(cameraX)
        || !std::isfinite(cameraY) || !std::isfinite(cameraZ)
        || pitch != interactPitch
        || std::remainder(yaw-interactYaw,360.F) != 0.0F
        || std::remainder(yaw-headYaw,360.F) != 0.0F) return false;
    constexpr float radians=0.01745329251994329577F;
    float const p=pitch*radians, y=yaw*radians;
    return std::fabs(cameraX+std::sin(y)*std::cos(p))<=0.0001F
        && std::fabs(cameraY+std::sin(p))<=0.0001F
        && std::fabs(cameraZ-std::cos(y)*std::cos(p))<=0.0001F;
}

// A send-side observation, NOT an acknowledgement by the server. Only a
// successfully forwarded genuine AuthInput without native item/block ownership
// may establish this proof. Identity and generation are never inferred from yaw.
struct ForwardedOrientationProof {
    void const* player{};
    void const* session{};
    void const* world{};
    std::thread::id thread{};
    std::uint64_t epoch{}, worldGeneration{}, tick{}, ownerToken{}, ownerEpoch{};
    float pitch{}, yaw{};
    bool valid{}, external{};
    void clear() noexcept { *this = {}; }
    void observe(void const* p, void const* s, void const* w, std::thread::id t,
        std::uint64_t e, std::uint64_t g, std::uint64_t n, float x, float y,
        bool fromExternal=false, std::uint64_t token=0, std::uint64_t owner=0) noexcept {
        clear();
        if (!p || !s || !w || !e || !g || !n || !std::isfinite(x) || !std::isfinite(y)) return;
        player=p; session=s; world=w; thread=t; epoch=e; worldGeneration=g;
        if (fromExternal && (!token || !owner)) return;
        tick=n; pitch=x; yaw=y; valid=true; external=fromExternal;
        ownerToken=token; ownerEpoch=owner;
    }
    [[nodiscard]] bool matches(void const* p, void const* s, void const* w,
        std::thread::id t, std::uint64_t e, std::uint64_t g,
        std::uint64_t n, float x, float y, bool forExternal=false,
        std::uint64_t token=0, std::uint64_t owner=0) const noexcept {
        return valid && external==forExternal && ownerToken==token && ownerEpoch==owner
            && p && s && w && e && g && n > tick
            && player==p && session==s && world==w && thread==t
            && epoch==e && worldGeneration==g
            && std::isfinite(x) && std::isfinite(y)
            && pitch == x
            && std::remainder(yaw-y,360.F) == 0.0F;
    }
};
}
