// LHolo - live projection anchor publication (value-only)
//
// The renderer owns the authoritative anchor inside ProjectionState, which is
// protected by the projection state mutex. A menu action (projection edit) must
// not take that mutex while it holds the structure-session mutex: the render
// path takes them in the opposite order. This small owner therefore publishes a
// copy of the anchor under its own mutex, written only by the render path.
//
// Contract:
//   * published only after a projection activation succeeded and its anchor was
//     recorded, so a consumer can trust the generation it carries;
//   * cleared whenever the projection is released (world exit, dimension
//     suspend, explicit disable), so a stale anchor can never be reused;
//   * readers get a value copy; no engine pointer is retained.

#pragma once

#include "projection/ProjectionTypes.h"

#include <mutex>
#include <optional>

namespace lholo::projection::detail {

class LiveAnchorPublication {
public:
    void publish(LiveProjectionAnchor anchor) {
        std::lock_guard lock(mMutex);
        mAnchor = anchor;
    }
    void clear() {
        std::lock_guard lock(mMutex);
        mAnchor.reset();
    }
    [[nodiscard]] std::optional<LiveProjectionAnchor> current() const {
        std::lock_guard lock(mMutex);
        return mAnchor;
    }
private:
    mutable std::mutex mMutex;
    std::optional<LiveProjectionAnchor> mAnchor;
};

inline LiveAnchorPublication& liveAnchorPublication() {
    static LiveAnchorPublication instance;
    return instance;
}

} // namespace lholo::projection::detail
