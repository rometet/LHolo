#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace lholo::structure::detail {

struct ClientViewSnapshot {
    float yaw{};
    std::array<float, 3> forward{};
    std::uint64_t worldEpoch{};
    bool gameplayInputEnabled{};
    std::uint64_t sampledAtMillis{};
    // Ground block under player's feet at request click time. Native tick
    // snapshots values only; async workers never touch player pointers.
    std::optional<std::array<int,3>> projectionAnchor;
    bool gameplayHudScreen{};
};

inline bool isGameplayHudScreen(std::string_view screen) noexcept {
    return screen == "hud_screen" || screen == "in_game_play_screen";
}
inline bool hudScreenAvailable(std::optional<ClientViewSnapshot> const& view,
                               std::uint64_t now) noexcept {
    return view && view->gameplayHudScreen && now >= view->sampledAtMillis
        && now - view->sampledAtMillis <= 250;
}

// Protected by the capture value-state mutex. Identity pointers are compared
// only; input and Present receive copied values, never an engine borrow.
class ClientViewState {
public:
    void publish(void const* level, void const* dimension, float yaw, std::array<float, 3> forward,
                 bool gameplayInputEnabled=false, std::uint64_t sampledAtMillis=0,
                 std::optional<std::array<int,3>> projectionAnchor=std::nullopt,
                 bool gameplayHudScreen=false) {
        if (level != mLevel || dimension != mDimension) ++mEpoch;
        mLevel = level;
        mDimension = dimension;
        mSnapshot = ClientViewSnapshot{yaw, forward, mEpoch, gameplayInputEnabled, sampledAtMillis,projectionAnchor,gameplayHudScreen};
    }
    void invalidate() noexcept {
        mSnapshot.reset();
        mLevel = mDimension = nullptr;
        ++mEpoch;
    }
    std::optional<ClientViewSnapshot> snapshot() const noexcept { return mSnapshot; }
private:
    void const* mLevel{};
    void const* mDimension{};
    std::uint64_t mEpoch{};
    std::optional<ClientViewSnapshot> mSnapshot;
};

} // namespace lholo::structure::detail
