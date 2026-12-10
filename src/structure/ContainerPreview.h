#pragma once
#include <memory>
#include <optional>
#include <string>
#include "mc/world/level/BlockPos.h"
class LocalPlayer;
class CompoundTag;
namespace lholo::structure::container_preview {
struct Target {
    BlockPos pos;
    std::string name;
    std::shared_ptr<CompoundTag const> nbt;
};
void tick(LocalPlayer& player);
bool visible();
void draw();
bool install();
bool uninstall();
void clear();
}
namespace lholo::projection {
std::optional<structure::container_preview::Target> containerPreviewTarget(LocalPlayer& player);
}
