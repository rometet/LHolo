#pragma once
// Pure QA policy regression. No game route is executed here.

#include "place/NativePlacementQa.h"

#include <string_view>

inline void runNativeQaPolicyChecks() {
    using namespace lholo::place::detail;

    auto off = parseQaPlacementSettings(false, "1", "1", "prime1");
    check(!off.compiled && !off.nativeOnly && !off.legacyComparator,
        "production build ignores QA environment switches");

    auto native = parseQaPlacementSettings(true, "", "", "");
    check(native.compiled && native.nativeOnly && !native.legacyComparator,
        "QA build defaults to native-only when the env switch is absent");
    check(native.rotationRoute == NativeRotationRoute::PostOrigin,
        "QA native-only defaults to post-origin with no extra input tick");

    check(parseQaPlacementSettings(true, "1", "", "fixed2").rotationRoute
            == NativeRotationRoute::FixedTwoPrime,
        "explicit fixed2 remains available");

    auto hybrid = parseQaPlacementSettings(true, "0", "", "");
    check(hybrid.compiled && !hybrid.nativeOnly && !hybrid.legacyComparator,
        "LHOLO_QA_NATIVE_ONLY=0 selects the hybrid comparator");

    auto legacy = parseQaPlacementSettings(true, "1", "1", "fixed2");
    check(legacy.nativeOnly && legacy.legacyComparator,
        "legacy comparator requires an explicit independent switch");

    check(parseQaPlacementSettings(true, "1", "", "stable").rotationRoute
            == NativeRotationRoute::Stable,
        "stable QA route parses");
    check(parseQaPlacementSettings(true, "1", "", "prime1").rotationRoute
            == NativeRotationRoute::OnePrime,
        "one-prime QA route parses");
    check(parseQaPlacementSettings(true, "1", "", "postorigin").rotationRoute
            == NativeRotationRoute::PostOrigin,
        "post-origin QA route parses");
    check(parseQaPlacementSettings(true, "1", "", "unknown-route").rotationRoute
            == NativeRotationRoute::FixedTwoPrime,
        "unknown QA route falls back to the conservative fixed two-prime control");

    // Labels are used in live QA logs; they must remain stable and distinct.
    for (std::size_t i = 0; i <= static_cast<std::size_t>(NativeOrientationClass::MissingPredictor); ++i) {
        auto const* name = nativeOrientationClassName(static_cast<NativeOrientationClass>(i));
        check(name && *name, "every orientation class has a label");
        check(std::string_view{name} != "unknown" || i == 0,
            "orientation class labels are meaningful outside Unknown");
        for (std::size_t j = 0; j < i; ++j)
            check(std::string_view{name} != nativeOrientationClassName(
                    static_cast<NativeOrientationClass>(j)),
                "orientation class labels are distinct");
    }
    for (std::size_t i = 0; i <= static_cast<std::size_t>(NativeRotationRoute::PostOrigin); ++i) {
        auto const* name = nativeRotationRouteName(static_cast<NativeRotationRoute>(i));
        check(name && *name, "every native rotation route has a label");
        for (std::size_t j = 0; j < i; ++j)
            check(std::string_view{name} != nativeRotationRouteName(
                    static_cast<NativeRotationRoute>(j)),
                "native rotation route labels are distinct");
    }

    // The test setter must be observable through the same accessors used by
    // placeBlock, then restored by the fixture reset.
    QaPlacementSettings injected{};
    injected.compiled = true;
    injected.nativeOnly = true;
    injected.rotationRoute = NativeRotationRoute::OnePrime;
    setQaPlacementSettingsForTest(injected);
    check(qaNativeOnly() && !qaLegacyComparator()
            && qaRotationRoute() == NativeRotationRoute::OnePrime,
        "offline QA setting injection is visible to the production accessors");
    setQaPlacementSettingsForTest({});
    // Send observation is scoped per native call; it never leaks into an
    // unrelated action and counts only the packets recorded inside the scope.
    {
        NativeSendObservation first{};
        NativeSendObservation second{};
        {
            NativeSendObservationScope scope(first);
            recordNativePlacePacket();
            recordNativePlacePacket();
            check(first.placePackets == 2, "native send observation counts place packets");
        }
        check(activeNativeSendObservation() == nullptr,
            "native send observation scope restores the previous observer");
        {
            NativeSendObservationScope scope(second);
            check(first.placePackets == 2,
                "a second observation scope starts empty without leaking");
        }
    }
}
