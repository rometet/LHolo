#pragma once
#include "place/DoorPlacementPlan.h"
#include <cstdint>
#include <memory>
class LocalPlayer;class BlockPos;class ItemStack;class ComplexInventoryTransaction;
namespace lholo::place::detail {
// Admission is not a send/ack. The caller leaves its Manual request pending.
[[nodiscard]] bool queueRotationPlacement(LocalPlayer&,BlockPos const& cell,std::int64_t cellKey,
    unsigned ghostId,int slot,ItemStack const&,float pitch,float yaw,
    std::unique_ptr<ComplexInventoryTransaction>,bool requireNativeRotationSync=false,
    bool requireStairWarmup=false,std::uint64_t inventorySwapSerial=0,
    bool requiresSneak=false,bool explicitRotation=true,DoorPlacementPlan const* door=nullptr);
[[nodiscard]] bool ownsQueuedPlacement(LocalPlayer&,BlockPos const&,unsigned ghostId);
// A pending AuthInput placement owns the selected slot until it is forwarded,
// canceled, or expires. Call before any speculative item switch or new plan.
[[nodiscard]] bool rotationPlacementBusy(LocalPlayer const&) noexcept;
// Only Praxis Flexible work yields Pro Place input; LHolo-owned queues keep
// their selected-stack protections without being misclassified as external.
[[nodiscard]] bool externalRotationPlacementBusy(LocalPlayer const&) noexcept;
[[nodiscard]] bool queueExternalRotationPlacement(LocalPlayer&,BlockPos const& cell,
    BlockPos const& support,unsigned targetBlockId,unsigned char face,int slot,ItemStack const&,
    float pitch,float yaw,std::unique_ptr<ComplexInventoryTransaction>,std::uint64_t ownerToken,
    std::uint64_t ownerEpoch,std::uint64_t worldGeneration,int dimension,std::uint32_t flags,
    float maxPickRange);
bool cancelExternalRotationPlacement(std::uint64_t ownerToken,std::uint64_t ownerEpoch) noexcept;
void cancelAllExternalRotationPlacements() noexcept;
[[nodiscard]] bool nativeSwapSenderReady() noexcept;
bool installRotationDeliveryHook();
bool uninstallRotationDeliveryHook();
}
