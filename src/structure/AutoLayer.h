#pragma once
#include "projection/ProjectionTypes.h"

namespace lholo::structure::detail {
struct AutoLayer {
    std::optional<projection::MaterialProgressKey> layer;
    std::optional<std::uint64_t> completeSince;
    bool armed{};

    int observe(projection::MaterialProgressKey key, projection::BuildProgress const& progress,
                int maxLayer, std::uint64_t now) {
        // Revisions change as blocks are placed. Only a change of view or
        // projection should invalidate the incomplete -> complete transition.
        key.progressRevision=0;
        if (layer!=key) {
            *this={};
            layer=key;
        }
        auto const step=key.layerDisplayMode==LayerDisplayMode::FromCurrent ? -1 : 1;
        if (key.layerDisplayMode==LayerDisplayMode::All || key.layerAxis==LayerAxis::Material
            || !progress.visibleTotal || key.displayLayer<0 || key.displayLayer>maxLayer
            || (step>0 ? key.displayLayer==maxLayer : key.displayLayer==0)) {
            *this={};
            return 0;
        }
        if (progress.visiblePlaced!=progress.visibleTotal) {
            armed=true;
            completeSince.reset();
            return 0;
        }
        if (!armed) return 0;
        if (!completeSince || now<*completeSince) completeSince=now;
        if (now-*completeSince<650) return 0;
        *this={};
        return step;
    }
};
}
