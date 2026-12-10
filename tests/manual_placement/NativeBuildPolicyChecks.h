#pragma once
// Pure route-policy regression for the unified native placement engine. These
// checks do not call Minecraft, GameMode, BDS or a server.

#include <cstddef>
#include <string_view>

inline void runNativeBuildPolicyChecks() {
    using namespace lholo::place::detail;

    NativeBuildConditions eligible{};
    eligible.hasGameMode = true;
    eligible.validFace = true;
    eligible.cellIsAir = true;
    eligible.hasRealSupport = true;
    eligible.supportFaceMapsToCell = true;
    eligible.withinReach = true;
    eligible.faceVisible = true;
    eligible.itemPresent = true;
    eligible.itemIsBlock = true;
    eligible.itemMatchesPlan = true;
    eligible.slotSelected = true;
    eligible.rotationIndependent = true;
    eligible.supportedBlockState = true;

    check(canNativeBuild(eligible), "native build route accepts a complete vanilla interaction");
    check(nativeBuildRejection(eligible) == NativeBuildReject::None,
        "native build route reports no rejection for an eligible target");

    auto rejectWith = [&](NativeBuildConditions c, NativeBuildReject expected, char const* message) {
        check(nativeBuildRejection(c) == expected, message);
        check(!canNativeBuild(c), "native build route fails closed for a rejected condition");
    };

    auto c = eligible; c.hasGameMode = false;
    rejectWith(c, NativeBuildReject::NoGameMode, "missing GameMode is rejected");
    c = eligible; c.validFace = false;
    rejectWith(c, NativeBuildReject::InvalidFace, "invalid support face is rejected");
    c = eligible; c.cellIsAir = false;
    rejectWith(c, NativeBuildReject::OccupiedCell, "occupied target cell is rejected");
    c = eligible; c.hasRealSupport = false;
    rejectWith(c, NativeBuildReject::NoRealSupport, "air support is routed away from buildBlock");
    c = eligible; c.supportFaceMapsToCell = false;
    rejectWith(c, NativeBuildReject::SupportFaceMismatch, "support face must map to the target cell");
    c = eligible; c.withinReach = false;
    rejectWith(c, NativeBuildReject::OutOfReach, "out-of-reach support is rejected");
    c = eligible; c.faceVisible = false;
    rejectWith(c, NativeBuildReject::FaceOccluded, "occluded support face is rejected");
    c = eligible; c.itemPresent = false;
    rejectWith(c, NativeBuildReject::MissingItem, "missing planned item is rejected");
    c = eligible; c.itemIsBlock = false;
    rejectWith(c, NativeBuildReject::ItemNotBlock, "non-block item is rejected");
    c = eligible; c.itemMatchesPlan = false;
    rejectWith(c, NativeBuildReject::ItemChanged, "changed stack identity is rejected");
    c = eligible; c.slotSelected = false;
    rejectWith(c, NativeBuildReject::SlotMismatch, "unselected slot is rejected");
    c = eligible; c.supportIsInteractive = true;
    rejectWith(c, NativeBuildReject::InteractiveSupport,
        "interactive support uses the explicit-use route, not buildBlock");
    c = eligible; c.rotationIndependent = false;
    rejectWith(c, NativeBuildReject::RotationSensitive,
        "rotation-sensitive target uses the explicit-use route, not buildBlock");
    c = eligible; c.supportedBlockState = false;
    rejectWith(c, NativeBuildReject::UnsupportedBlockState,
        "unsupported block state is rejected");

    // Target geometry and stack checks have priority; GameMode availability is
    // the last gate so an ineligible target can still use the explicit route.
    c = eligible; c.hasGameMode = false; c.validFace = false; c.itemPresent = false;
    check(nativeBuildRejection(c) == NativeBuildReject::InvalidFace,
        "route rejection keeps a stable target-geometry priority");
    c = eligible; c.validFace = false; c.cellIsAir = false;
    check(nativeBuildRejection(c) == NativeBuildReject::InvalidFace,
        "invalid face precedes cell occupancy");
    c = eligible; c.hasGameMode = false; c.supportedBlockState = false;
    check(nativeBuildRejection(c) == NativeBuildReject::UnsupportedBlockState,
        "unsupported block state precedes GameMode availability");

    // Every reason has a non-empty, distinct diagnostic label.
    for (std::size_t i = 0; i <= static_cast<std::size_t>(NativeBuildReject::UnsupportedBlockState); ++i) {
        auto const* name = nativeBuildRejectReason(static_cast<NativeBuildReject>(i));
        check(name && *name, "every native build rejection has a label");
        check(std::string_view{name} != "unknown", "every native build rejection is named");
        for (std::size_t j = 0; j < i; ++j)
            check(std::string_view{name} != nativeBuildRejectReason(static_cast<NativeBuildReject>(j)),
                "native build rejection labels are distinct");
    }

    // The dispatch marker must be scoped to the exact native call. Nested
    // scopes restore correctly and an idle thread reports no engine ownership.
    check(!nativeDispatchInProgress(), "native dispatch marker starts clear");
    {
        NativeDispatchScope outer;
        check(nativeDispatchInProgress(), "native dispatch scope marks engine ownership");
        {
            NativeDispatchScope inner;
            check(nativeDispatchInProgress(), "nested native dispatch scope remains marked");
        }
        check(nativeDispatchInProgress(), "inner scope does not clear the outer engine ownership");
    }
    check(!nativeDispatchInProgress(), "native dispatch marker clears after the engine call");
}
