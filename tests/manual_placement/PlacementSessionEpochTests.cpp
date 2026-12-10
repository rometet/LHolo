// Pending vanilla use-on Stop belongs to a dimension/world session, not to
// the current manual button epoch. This executable uses the real state body.
#include "place/PlacementState.h"

#include <cassert>
#include <cstdint>
#include <iostream>

int main() {
    auto& state = lholo::place::detail::PlacementState::getInstance();
    auto const before = state.placementSessionEpoch();
    state.resetManualInput();
    assert(state.placementSessionEpoch() == before);
    state.resetDimensionSession();
    assert(state.placementSessionEpoch() == before + 1);
    auto const sameDimensionNewWorld = state.placementSessionEpoch();
    state.resetWorldSession();
    assert(state.placementSessionEpoch() == sameDimensionNewWorld + 1);
    std::cout << "PlacementSessionEpoch: 3 checks, 0 failures\n";
}
