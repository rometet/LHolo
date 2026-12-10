// LHolo - QA-only native placement policy.
//
// This header is intentionally independent of Minecraft and LeviLamina so the
// route parser and classification can be unit-tested offline. The normal
// production build compiles this file but never enables the QA route: it is
// gated by LHOLO_NATIVE_PLACEMENT_QA in xmake and by an explicit environment
// variable at runtime. The known-good hybrid/legacy path remains available as
// an explicit A/B comparator.

#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace lholo::place::detail {

// Why a directional target cannot use the ordinary immediate native build.
// This is a planner/route classification, not a server acknowledgement.
enum class NativeOrientationClass : std::uint8_t {
    Unknown = 0,
    Stable,           // current rotation reproduces the projected state
    NeedsRotation,    // only a bounded alternate rotation matched
    NoLegalCandidate, // bounded legal support/click search found nothing
    MissingPredictor, // this family has no bounded native predictor route
};

enum class NativeRotationRoute : std::uint8_t {
    Stable = 0,     // immediate build only when Stable; otherwise fixed2
    FixedTwoPrime,  // conservative control: two genuine rotation inputs
    OnePrime,       // one rotation input, build on the next genuine input
    PostOrigin,     // one rotation input, build after its origin returned
};

[[nodiscard]] constexpr char const* nativeOrientationClassName(
    NativeOrientationClass value
) noexcept {
    switch (value) {
    case NativeOrientationClass::Unknown: return "unknown";
    case NativeOrientationClass::Stable: return "stable";
    case NativeOrientationClass::NeedsRotation: return "needs-rotation";
    case NativeOrientationClass::NoLegalCandidate: return "no-legal-candidate";
    case NativeOrientationClass::MissingPredictor: return "missing-predictor";
    }
    return "unknown";
}

[[nodiscard]] constexpr char const* nativeRotationRouteName(
    NativeRotationRoute value
) noexcept {
    switch (value) {
    case NativeRotationRoute::Stable: return "stable";
    case NativeRotationRoute::FixedTwoPrime: return "fixed2";
    case NativeRotationRoute::OnePrime: return "prime1";
    case NativeRotationRoute::PostOrigin: return "postorigin";
    }
    return "fixed2";
}

[[nodiscard]] constexpr NativeRotationRoute parseNativeRotationRoute(
    std::string_view value
) noexcept {
    if (value == "stable") return NativeRotationRoute::Stable;
    if (value == "prime1" || value == "one-prime") return NativeRotationRoute::OnePrime;
    if (value == "postorigin" || value == "post-origin") {
        return NativeRotationRoute::PostOrigin;
    }
    return NativeRotationRoute::FixedTwoPrime;
}

struct QaPlacementSettings {
    bool compiled{};
    bool nativeOnly{};
    bool legacyComparator{};
    NativeRotationRoute rotationRoute{NativeRotationRoute::FixedTwoPrime};
};

// Pure parser used by the runtime env reader and by offline regression tests.
// `compiled` is false for the normal production build; then both QA switches
// are forced off regardless of the environment.
[[nodiscard]] constexpr QaPlacementSettings parseQaPlacementSettings(
    bool compiled,
    std::string_view nativeOnly,
    std::string_view legacyComparator,
    std::string_view rotationRoute
) noexcept {
    QaPlacementSettings result{};
    result.compiled = compiled;
    if (!compiled) return result;
    // A QA build is native-only by default. Setting the variable to 0 selects
    // the existing hybrid route for comparison; legacyComparator is separate
    // and always explicit.
    result.nativeOnly = !(nativeOnly == "0" || nativeOnly == "false"
        || nativeOnly == "off");
    result.legacyComparator = legacyComparator == "1"
        || legacyComparator == "true" || legacyComparator == "on";
    // Use the post-origin route on ordinary QA launches; explicit overrides remain available.
    result.rotationRoute = rotationRoute.empty()
        ? NativeRotationRoute::PostOrigin : parseNativeRotationRoute(rotationRoute);
    return result;
}

namespace qa_detail {
inline QaPlacementSettings& storage() noexcept {
    static QaPlacementSettings value{};
    return value;
}
inline bool& initialized() noexcept {
    static bool value{};
    return value;
}
} // namespace qa_detail

[[nodiscard]] inline QaPlacementSettings const& qaPlacementSettings() noexcept {
#ifdef LHOLO_NATIVE_PLACEMENT_QA
    constexpr bool compiled = true;
#else
    constexpr bool compiled = false;
#endif
    if (!qa_detail::initialized()) {
        qa_detail::initialized() = true;
        auto const read = [](char const* name) -> std::string {
#ifdef _MSC_VER
            char* buffer{};
            std::size_t length{};
            if (_dupenv_s(&buffer, &length, name) != 0 || !buffer) return {};
            std::string value{buffer};
            std::free(buffer);
            return value;
#else
            auto const* value = std::getenv(name);
            return value ? std::string{value} : std::string{};
#endif
        };
        qa_detail::storage() = parseQaPlacementSettings(
            compiled,
            read("LHOLO_QA_NATIVE_ONLY"),
            read("LHOLO_QA_LEGACY"),
            read("LHOLO_QA_ROTATION_ROUTE"));
    }
    return qa_detail::storage();
}

// Offline tests install an explicit snapshot. They never call the env reader.
inline void setQaPlacementSettingsForTest(QaPlacementSettings value) noexcept {
    qa_detail::storage() = value;
    qa_detail::initialized() = true;
}

[[nodiscard]] inline bool qaNativeOnly() noexcept {
    auto const& settings = qaPlacementSettings();
    return settings.compiled && settings.nativeOnly;
}

[[nodiscard]] inline bool qaLegacyComparator() noexcept {
    auto const& settings = qaPlacementSettings();
    return settings.compiled && settings.nativeOnly && settings.legacyComparator;
}

[[nodiscard]] inline NativeRotationRoute qaRotationRoute() noexcept {
    return qaPlacementSettings().rotationRoute;
}

} // namespace lholo::place::detail
