// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Unified native placement route policy. This header is pure value logic so it
// can be compiled by the production client and by the portable executor
// fixture without touching Minecraft, LeviLamina, BDS or a server.
//
// LHolo uses two native delivery shapes:
//
//   * GameMode::buildBlock for a normal vanilla interaction against a real,
//     visible support block. This is the ordinary manual/right-click route and
//     lets Bedrock perform its own placement prediction and wire serialization.
//   * An explicit use transaction (possibly carried by PlayerAuthInput for a
//     proven interaction rotation) when the projection needs an exact click
//     point, an air mPos, or an orientation that buildBlock cannot express.
//
// The route is chosen before any action from target geometry and the real
// selected stack. A failed native build is never followed by a synthetic
// transaction for the same action; that would be a duplicate action. The
// explicit-use route is a separate, deterministic choice.

#pragma once

#include <cstdint>

namespace lholo::place::detail {

// Marker for LHolo-owned native calls. PlaceHelper's manual input hooks must
// forward these calls to the vanilla origin instead of interpreting them as the
// player's right-click. The marker is scoped to the exact GameMode dispatch;
// player-originated native input always runs without it.
//
// A function-local thread_local keeps one instance for the program even when
// the header is included by more than one translation unit in the client DLL.
inline unsigned& nativeDispatchDepth() noexcept {
    thread_local unsigned depth = 0;
    return depth;
}

class NativeDispatchScope {
public:
    NativeDispatchScope() noexcept { ++nativeDispatchDepth(); }
    ~NativeDispatchScope() noexcept { --nativeDispatchDepth(); }
    NativeDispatchScope(NativeDispatchScope const&)            = delete;
    NativeDispatchScope& operator=(NativeDispatchScope const&) = delete;
    NativeDispatchScope(NativeDispatchScope&&)                 = delete;
    NativeDispatchScope& operator=(NativeDispatchScope&&)      = delete;
};

[[nodiscard]] inline bool nativeDispatchInProgress() noexcept {
    return nativeDispatchDepth() != 0;
}

// Why buildBlock is not used for a planned target. RotationSensitive is not a
// failure: the caller must use the explicit native use route for that target.
enum class NativeBuildReject : std::uint8_t {
    None = 0,
    NoGameMode,
    InvalidFace,
    OccupiedCell,
    NoRealSupport,
    SupportFaceMismatch,
    OutOfReach,
    FaceOccluded,
    MissingItem,
    ItemNotBlock,
    ItemChanged,
    SlotMismatch,
    InteractiveSupport,
    RotationSensitive,
    UnsupportedBlockState,
};

// All fields are observations made immediately before dispatch. The names are
// deliberately concrete so the route cannot quietly depend on a placement mode.
struct NativeBuildConditions {
    bool hasGameMode{};
    bool validFace{};
    bool cellIsAir{};
    bool hasRealSupport{};
    bool supportFaceMapsToCell{};
    bool withinReach{};
    bool faceVisible{};
    bool itemPresent{};
    bool itemIsBlock{};
    bool itemMatchesPlan{};
    bool slotSelected{};
    bool supportIsInteractive{};
    bool rotationIndependent{};
    bool supportedBlockState{};
};

// Check order is intentional: the target geometry and the real selected stack
// are examined before GameMode availability, because an ineligible target must
// keep its explicit-use route even if the GameMode pointer is unexpectedly
// absent. A rotation-sensitive target is routed to the explicit-use path rather
// than treated as an impossible target.
[[nodiscard]] constexpr NativeBuildReject nativeBuildRejection(
    NativeBuildConditions const& c
) noexcept {
    if (!c.validFace) return NativeBuildReject::InvalidFace;
    if (!c.cellIsAir) return NativeBuildReject::OccupiedCell;
    if (!c.hasRealSupport) return NativeBuildReject::NoRealSupport;
    if (!c.supportFaceMapsToCell) return NativeBuildReject::SupportFaceMismatch;
    if (!c.withinReach) return NativeBuildReject::OutOfReach;
    if (!c.faceVisible) return NativeBuildReject::FaceOccluded;
    if (!c.itemPresent) return NativeBuildReject::MissingItem;
    if (!c.itemIsBlock) return NativeBuildReject::ItemNotBlock;
    if (!c.itemMatchesPlan) return NativeBuildReject::ItemChanged;
    if (!c.slotSelected) return NativeBuildReject::SlotMismatch;
    if (c.supportIsInteractive) return NativeBuildReject::InteractiveSupport;
    if (!c.rotationIndependent) return NativeBuildReject::RotationSensitive;
    if (!c.supportedBlockState) return NativeBuildReject::UnsupportedBlockState;
    if (!c.hasGameMode) return NativeBuildReject::NoGameMode;
    return NativeBuildReject::None;
}

[[nodiscard]] constexpr bool canNativeBuild(
    NativeBuildConditions const& c
) noexcept {
    return nativeBuildRejection(c) == NativeBuildReject::None;
}

[[nodiscard]] constexpr char const* nativeBuildRejectReason(
    NativeBuildReject reason
) noexcept {
    switch (reason) {
    case NativeBuildReject::None: return "eligible";
    case NativeBuildReject::NoGameMode: return "no-gamemode";
    case NativeBuildReject::InvalidFace: return "invalid-face";
    case NativeBuildReject::OccupiedCell: return "occupied-cell";
    case NativeBuildReject::NoRealSupport: return "no-real-support";
    case NativeBuildReject::SupportFaceMismatch: return "support-face-mismatch";
    case NativeBuildReject::OutOfReach: return "out-of-reach";
    case NativeBuildReject::FaceOccluded: return "face-occluded";
    case NativeBuildReject::MissingItem: return "missing-item";
    case NativeBuildReject::ItemNotBlock: return "item-not-block";
    case NativeBuildReject::ItemChanged: return "item-changed";
    case NativeBuildReject::SlotMismatch: return "slot-mismatch";
    case NativeBuildReject::InteractiveSupport: return "interactive-support";
    case NativeBuildReject::RotationSensitive: return "rotation-sensitive";
    case NativeBuildReject::UnsupportedBlockState: return "unsupported-block-state";
    }
    return "unknown";
}

} // namespace lholo::place::detail
