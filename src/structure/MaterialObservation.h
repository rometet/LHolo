#pragma once
#include <algorithm>
#include <cstdint>
#include <array>
#include <cstddef>
#include <string_view>
namespace lholo::structure {
// One byte per cell. Low bits retain the old body/liquid presence contract.
// Unknown is zero; unloaded cells retain their last confirmed observation.
inline constexpr std::uint8_t MaterialObserved = 0x80;
constexpr std::uint8_t materialObservation(unsigned body, bool liquid) noexcept {
    body = std::min(body, 8u);
    return static_cast<std::uint8_t>(MaterialObserved | (body << 2) | (body ? 1u : 0u) | (liquid ? 2u : 0u));
}
constexpr bool materialObserved(std::uint8_t value) noexcept { return (value & MaterialObserved) != 0; }
constexpr unsigned materialObservedQuantity(std::uint8_t value, bool liquid) noexcept {
    return liquid ? unsigned((value & 2u) != 0) : unsigned((value >> 2) & 15u);
}
// Paired blocks must be opposite halves of the same block family, with
// reciprocal offsets. A bed head's native item conversion may return an
// entirely different aux/identity, so it cannot be the pairing authority.
constexpr bool materialPairMatches(std::string_view aFamily, std::string_view bFamily,
    std::array<int,3> aOffset, std::array<int,3> bOffset,
    bool aSecondary, bool bSecondary, std::size_t aBucket, std::size_t bBucket) {
    if(aFamily!=bFamily || aSecondary==bSecondary) return false;
    if(aFamily!="minecraft:bed" && aBucket!=bBucket) return false;
    if(aOffset==std::array<int,3>{})return false;
    for(int i=0;i<3;++i)if(aOffset[i]!=-bOffset[i])return false;
    return true;
}
constexpr std::size_t materialPairOwner(std::size_t first, std::size_t second, bool firstSecondary) {
    return firstSecondary?second:first;
}
struct MaterialUnits {
    std::uint64_t total{}, placed{}, unknown{};
    constexpr bool operator==(MaterialUnits const&) const = default;
    constexpr std::uint64_t remaining() const { return total - std::min(total, placed); }
    constexpr std::uint64_t confirmedRemaining() const { return remaining() - std::min(remaining(), unknown); }
};
constexpr MaterialUnits observedUnits(unsigned quantity, std::uint8_t observation, bool liquid) {
    if (!materialObserved(observation)) return {quantity, 0, quantity};
    return {quantity, std::min(quantity, materialObservedQuantity(observation, liquid)), 0};
}
constexpr MaterialUnits pairedUnits(std::uint8_t first, std::uint8_t second) {
    if (materialObservedQuantity(first,false) || materialObservedQuantity(second,false)) return {1,1,0};
    return {1,0,(!materialObserved(first) || !materialObserved(second)) ? 1u : 0u};
}
inline void addUnits(MaterialUnits& target, MaterialUnits value) {
    target.total += value.total; target.placed += value.placed; target.unknown += value.unknown;
}
inline bool subtractUnits(MaterialUnits& target, MaterialUnits value) {
    if (target.total < value.total || target.placed < value.placed || target.unknown < value.unknown) return false;
    target.total -= value.total; target.placed -= value.placed; target.unknown -= value.unknown; return true;
}
}
