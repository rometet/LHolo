// LHolo logic tests: pure projection rules and progress publication.
// Run with: xmake r LHoloLogicTests

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <fstream>
#include <nlohmann/json.hpp>
#include <future>
#include <limits>
#include <span>
#include <sstream>
#include <string_view>
#include <thread>
#include <vector>

#include "app/HookLifecycle.h"
#include "app/NativeCallbackBoundary.h"
#include "app/ScopeExit.h"
#include "app/InitializationTransaction.h"
#include "app/FutureResult.h"
#include "overlay/ImGuiFrameRecovery.h"
#include "block/BlockPlacementRules.h"
#include "ManualPlacementChecks.h"
#include "ProjectionPickBlockChecks.h"
#include "ProjectionEditChecks.h"
#include "ProjectionEditDraftChecks.h"
#include "EasyPlaceTelemetryChecks.h"
#include "WorldEditChecks.h"
#include "ManualVerificationChecks.h"
#include "DirectMenuChecks.h"
#include "ActiveProjectionChecks.h"
#include "CompanionCallbackChecks.h"
#include "ComparisonStyleChecks.h"
#include "VerifierHighlightChecks.h"
#include "ProjectedPistonChecks.h"
#include "ProjectedMeshSortChecks.h"
#include "ProjectionCorrectionBatchPolicyChecks.h"
#include "i18n/Message.h"
#include "i18n/Translator.h"
#include "input/ViewMoveBasis.h"
#include "place/PlacementState.h"
#include "place/PlacementAvailabilityPolicy.h"
#include "place/NativeInventorySwap.h"
#include "place/EasyPlaceBurstPolicy.h"
#include "place/FloorBandGeometry.h"
#include "projection/core/ProjectionLiquidCompatColor.h"
#include "projection/core/ProjectionLiquidAppearance.h"
#include "projection/core/ProjectionTransparentOrder.h"
#include "projection/core/ProjectionLiquidFaceCull.h"
#include "projection/core/ProjectionLiquidUv.h"
#include "projection/core/LiquidReplayRules.h"
#include "projection/core/ProjectionRules.h"
#include "projection/ProjectionTypes.h"
#include "projection/core/ProjectionCoordinateBounds.h"
#include "projection/world/ProjectionWorldLookup.h"
#include "render/RenderCameraPosition.h"
#include "projection/runtime/ProjectionProgress.h"
#include "projection/runtime/ProjectionActivationRequests.h"
#include "projection/mesh/WorkerTaskBoundary.h"
#include "projection/mesh/SingleTaskWorker.h"
#include "projection/mesh/SectionBlockSnapshot.h"
#include "projection/mesh/SectionBlockTransformCache.h"
#include "projection/mesh/RedstoneNativeRenderPass.h"
#include "projection/mesh/RedstoneCurrentShapeIsolation.h"
#include "projection/world/ProjectionVirtualAirPolicy.h"
#include "SectionSnapshotChecks.h"
#include "SectionBlockTransformCacheChecks.h"
#include "LocalCorrectionPriorityGridChecks.h"
#include "OpaqueOutlineEdgeGridChecks.h"
#include "CorrectionFaceMaskChecks.h"
#include "CorrectionFillRunChecks.h"
#include "PresentFrameStatsChecks.h"
#include "projection/mesh/TransparentQuadSort.h"
#include "projection/runtime/MeshDiagnosticGate.h"
#include "projection/runtime/EpochFailure.h"
#include "settings/SettingsStore.h"
#include "structure/SharedPlacementOrigin.h"
#include "structure/StructureSession.h"
#include "structure/ClientViewState.h"
#include "structure/MaterialTypePresence.h"
#include "structure/MaterialObservation.h"
#include "structure/MaterialMultiplier.h"
#include "io/MaterialJeExport.h"
#include "structure/MaterialCountDelta.h"
#include "structure/MaterialGrabRules.h"
#include "structure/MaterialGrabTargetPolicy.h"
#include "structure/InventoryCountRules.h"
#include "structure/InventoryCountJournal.h"
#include "structure/MaterialLedger.h"
#include "structure/MaterialLedgerWorker.h"
#include "ui/VerifierHudConsistency.h"
#include "structure/LoadIntent.h"
#include "structure/capture/CaptureBounds.h"
#include "structure/capture/CaptureChunkLayout.h"
#include "structure/capture/CaptureRequests.h"
#include "structure/StructureUiState.h"
#include "structure/java_to_bedrock/JavaBlockEntityToBedrock.h"
#include "ui/HotkeyFormat.h"
#include "HudControlChecks.h"

#include <Windows.h>
#include "SchematicChecks.h"
#include "io/AtomicOutput.h"

#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#ifdef DELETE
#undef DELETE
#endif

namespace {

int gChecks = 0;
int gFailures = 0;

#define LHOLO_CHECK(cond)                                     \
    do {                                                      \
        ++gChecks;                                            \
        if (!(cond)) {                                        \
            ++gFailures;                                      \
            std::fprintf(stderr, "FAIL %s:%d: %s\n",          \
                __FILE__, __LINE__, #cond);                   \
        }                                                     \
    } while (false)

using namespace lholo::projection::detail;
using lholo::structure::LoadedStructure;

bool expectBlockPos(BlockPos const& pos, int x, int y, int z) {
    return pos.x == x && pos.y == y && pos.z == z;
}

void testEasyPlaceBurstPolicy() {
    using lholo::place::detail::burstPacketStackCount;
    using lholo::place::detail::burstCanContinue;
    LHOLO_CHECK(burstPacketStackCount(64, 64, 0) == 64);
    LHOLO_CHECK(burstPacketStackCount(64, 64, 1) == 63);
    LHOLO_CHECK(burstPacketStackCount(64, 62, 1) == 62);
    LHOLO_CHECK(burstPacketStackCount(4, 4, 3) == 1);
    LHOLO_CHECK(burstPacketStackCount(4, 4, 4) == 0);
    LHOLO_CHECK(burstPacketStackCount(4, 0, 1) == 0);
    LHOLO_CHECK(burstPacketStackCount(0, 4, 0) == 0);
    LHOLO_CHECK(burstPacketStackCount(4, 4, -1) == 0);
    LHOLO_CHECK(burstPacketStackCount(1, 1, 3, true) == 1);
    LHOLO_CHECK(burstPacketStackCount(1, 1, 3, false) == 0);
    LHOLO_CHECK(burstPacketStackCount(1, 0, 1, true) == 0);
    LHOLO_CHECK(burstPacketStackCount(0, 1, 0, true) == 0);
    LHOLO_CHECK(burstPacketStackCount(1, 1, -1, true) == 0);
    LHOLO_CHECK(burstCanContinue(0, false, false, false, true));
    LHOLO_CHECK(burstCanContinue(1, true, true, true, false));
    LHOLO_CHECK(!burstCanContinue(1, false, true, true, false));
    LHOLO_CHECK(!burstCanContinue(1, true, false, true, false));
    LHOLO_CHECK(!burstCanContinue(1, true, true, false, false));
    LHOLO_CHECK(!burstCanContinue(1, true, true, true, true));
    using lholo::place::detail::firstEligibleBottomUpColumnOffset;
    std::vector<int> order;
    auto const lowest=firstEligibleBottomUpColumnOffset(4,[&](int offset){
        order.push_back(offset);return offset==2;
    });
    LHOLO_CHECK(lowest==2 && order==std::vector<int>({3,2}));
    LHOLO_CHECK(firstEligibleBottomUpColumnOffset(4,[](int o){return o==3;})==3);
    LHOLO_CHECK(firstEligibleBottomUpColumnOffset(4,[](int o){return o==0;})==0);
    LHOLO_CHECK(firstEligibleBottomUpColumnOffset(4,[](int){return false;})==-1);
    LHOLO_CHECK(firstEligibleBottomUpColumnOffset(1,[](int o){return o==0;})==0);
    LHOLO_CHECK(firstEligibleBottomUpColumnOffset(0,[](int o){return o==0;})==0);
    LHOLO_CHECK(firstEligibleBottomUpColumnOffset(999,[](int o){return o==4;})==-1);
}

void testEasyPlaceFloorBandGeometry() {
    using lholo::place::detail::FloorBandCell;
    using lholo::place::detail::floorBandCell;
    using lholo::place::detail::kFloorBandOffsets;
    FloorBandCell const anchor{12, 70, -3};
    LHOLO_CHECK((kFloorBandOffsets == std::array<int, 4>{0, 1, 2, 3}));
    // The first block is ALWAYS the aimed cell.
    LHOLO_CHECK(floorBandCell(anchor, 0.0f, 1.0f, 0)
        == (FloorBandCell{12, 70, -3}));
    // Looking toward +Z means go forward +Z (NOT to the left along X).
    LHOLO_CHECK(floorBandCell(anchor, 0.0f, 1.0f, 1)
        == (FloorBandCell{12, 70, -2}));
    LHOLO_CHECK(floorBandCell(anchor, 0.0f, 1.0f, 3)
        == (FloorBandCell{12, 70, 0}));
    // Looking toward -Z means -Z; turn around and the stripe reverses.
    LHOLO_CHECK(floorBandCell(anchor, 0.0f, -1.0f, 2)
        == (FloorBandCell{12, 70, -5}));
    // Looking toward X means that the X coordinate, not Z, advances.
    LHOLO_CHECK(floorBandCell(anchor, 1.0f, 0.0f, 2)
        == (FloorBandCell{14, 70, -3}));
    LHOLO_CHECK(floorBandCell(anchor, -1.0f, 0.0f, 2)
        == (FloorBandCell{10, 70, -3}));
    LHOLO_CHECK(floorBandCell(anchor, 0.8f, 0.3f, 3)
        == (FloorBandCell{15, 70, -3}));
    LHOLO_CHECK(floorBandCell(anchor, -0.2f, -0.8f, 3)
        == (FloorBandCell{12, 70, -6}));
    LHOLO_CHECK(floorBandCell({12, -60, -3}, 0, 1, 2)
        == (FloorBandCell{12, -60, -1}));
    // Never walk backwards or sideways at vertical pitch / invalid heading.
    LHOLO_CHECK(!floorBandCell(anchor, 0.0f, 1.0f, -1));
    LHOLO_CHECK(!floorBandCell(anchor, 0.0f, 1.0f, 4));
    LHOLO_CHECK(!floorBandCell(anchor, 0.0f, 0.0f, 1));
    LHOLO_CHECK(!floorBandCell(anchor,
        (std::numeric_limits<float>::quiet_NaN)(), 0.0f, 1));
    LHOLO_CHECK(!floorBandCell({(std::numeric_limits<int>::max)(), 70, 0},
        1.0f, 0.0f, 2));
    LHOLO_CHECK(!floorBandCell({0, 70, (std::numeric_limits<int>::min)()},
        0.0f, -1.0f, 1));

    using lholo::place::detail::floorNativeVerticalDeepslate;
    LHOLO_CHECK(floorNativeVerticalDeepslate("minecraft:deepslate", "y", 1, true));
    LHOLO_CHECK(!floorNativeVerticalDeepslate("minecraft:deepslate", "x", 1, true));
    LHOLO_CHECK(!floorNativeVerticalDeepslate("minecraft:deepslate", "z", 1, true));
    LHOLO_CHECK(!floorNativeVerticalDeepslate("minecraft:deepslate", "y", 2, true));
    LHOLO_CHECK(!floorNativeVerticalDeepslate("minecraft:deepslate", "y", 1, false));
    LHOLO_CHECK(!floorNativeVerticalDeepslate("minecraft:oak_log", "y", 1, true));
    LHOLO_CHECK(!floorNativeVerticalDeepslate("minecraft:stone", "", 1, true));
    LHOLO_CHECK(!floorNativeVerticalDeepslate("minecraft:deepslate", "", 1, true));
}

void testEasyPlaceColumnLookup() {
    // Rendering remains restricted to the chosen Y layer. Only the
    // explicitly opt-in Easy Place downward scan may query hidden layers.
    auto loaded = std::make_shared<LoadedStructure>();
    loaded->sizeX = 1;
    loaded->sizeY = 4;
    loaded->sizeZ = 1;
    for (int y = 0; y < 4; ++y) {
        LoadedStructure::RenderBlock block;
        block.x = 0;
        block.y = y;
        block.z = 0;
        loaded->renderBlocks.push_back(block);
    }
    ProjectionWorldLookup const lookup(
        loaded, {0, 0, 0}, 0, 0,
        lholo::structure::LayerAxis::Y,
        lholo::structure::LayerDisplayMode::Single, 3, {}
    );
    LHOLO_CHECK(lookup.indexAt({0, 3, 0}).has_value());
    LHOLO_CHECK(!lookup.indexAt({0, 2, 0}).has_value());
    LHOLO_CHECK(!lookup.indexAt({0, 1, 0}).has_value());
    LHOLO_CHECK(lookup.indexAtAnyLayer({0, 2, 0}).has_value());
    LHOLO_CHECK(lookup.indexAtAnyLayer({0, 1, 0}).has_value());
    LHOLO_CHECK(lookup.indexAtAnyLayer({0, 0, 0}).has_value());
    LHOLO_CHECK(!lookup.indexAtAnyLayer({1, 2, 0}).has_value());
    LHOLO_CHECK(!lookup.indexAtAnyLayer({0, -1, 0}).has_value());

    auto& state = lholo::place::detail::PlacementState::getInstance();
    auto const original = state.easyPlaceColumnDepth();
    state.setEasyPlaceColumnDepth(4);
    LHOLO_CHECK(state.easyPlaceColumnDepth() == 4);
    state.setEasyPlaceColumnDepth(0);
    LHOLO_CHECK(state.easyPlaceColumnDepth() == 1);
    state.setEasyPlaceColumnDepth(100);
    LHOLO_CHECK(state.easyPlaceColumnDepth() == 4);
    state.setEasyPlaceColumnDepth(original);
}

void testTransparentQuadSort() {
    auto const keyA = transparentSortKey(glm::vec3{1.24f, -0.01f, 2.0f});
    auto const keyB = transparentSortKey(glm::vec3{1.25f, -0.01f, 2.0f});
    LHOLO_CHECK(keyA && (*keyA)[0] == 4 && (*keyA)[1] == -1 && (*keyA)[2] == 8);
    LHOLO_CHECK(keyB && (*keyB)[0] == 5);

    std::vector<glm::vec3> positions;
    for (float z : {1.0f, 5.0f, 3.0f}) {
        positions.push_back({0, 0, z}); positions.push_back({1, 0, z});
        positions.push_back({1, 1, z}); positions.push_back({0, 1, z});
    }
    auto const order = transparentQuadOrder(positions, glm::vec3{0, 0, 0});
    LHOLO_CHECK(order && order->size() == 3);
    LHOLO_CHECK(order && (*order)[0] == 1 && (*order)[1] == 2 && (*order)[2] == 0);
    LHOLO_CHECK(order && transparentQuadOrderChanged(*order));
    // GPU-sort reuse: identity starts with no retained order, exact equality
    // keeps the uploaded buffer, and even one changed primitive requires it.
    std::vector<std::size_t> identity{0, 1, 2};
    LHOLO_CHECK(transparentSortOrderMatchesGpu(std::span<std::size_t const>{}, identity));
    LHOLO_CHECK(order && !transparentSortOrderMatchesGpu(std::span<std::size_t const>{}, *order));
    LHOLO_CHECK(order && transparentSortOrderMatchesGpu(*order, *order));
    LHOLO_CHECK(order && !transparentSortOrderMatchesGpu(identity, *order));
    LHOLO_CHECK(!transparentSortOrderMatchesGpu(
        std::vector<std::size_t>{1, 2}, std::vector<std::size_t>{1, 2, 0}));

    std::vector<int> values{0,1,2,3, 10,11,12,13, 20,21,22,23};
    LHOLO_CHECK(order && reorderQuadVertexField(values, *order));
    LHOLO_CHECK(values == std::vector<int>({10,11,12,13, 20,21,22,23, 0,1,2,3}));
    std::vector<glm::vec3> invalid(5);
    LHOLO_CHECK(!transparentQuadOrder(invalid, glm::vec3{0, 0, 0}));
}

void testLiquidReplayRules() {
    using Candidate = PraxisLiquidMaterialCandidate;
    // Exact Replay candidate B only needs its own native material. A missing
    // diagnostic/fallback material must not hide a successfully built liquid.
    LHOLO_CHECK(liquidReplayMaterialReady(Candidate::BlendBlock, false, true));
    LHOLO_CHECK(liquidReplayMaterialReady(Candidate::BlendBlock, true, true));
    LHOLO_CHECK(!liquidReplayMaterialReady(Candidate::BlendBlock, true, false));
    LHOLO_CHECK(!liquidReplayMaterialReady(Candidate::BlendBlock, false, false));
    LHOLO_CHECK(liquidReplayMaterialReady(Candidate::SignText, true, false));
    LHOLO_CHECK(!liquidReplayMaterialReady(Candidate::SignText, false, true));
    LHOLO_CHECK(retainedLiquidMaterial(true, true) == Candidate::SignText);
    LHOLO_CHECK(retainedLiquidMaterial(true, false) == Candidate::SignText);
    LHOLO_CHECK(retainedLiquidMaterial(false, true) == Candidate::BlendBlock);
    LHOLO_CHECK(!retainedLiquidMaterial(false, false));
    auto const intMaximum = static_cast<std::size_t>((std::numeric_limits<int>::max)());
    LHOLO_CHECK(replayVertexCountFits(intMaximum));
    LHOLO_CHECK(!replayVertexCountFits(intMaximum + 1));
    auto const combined = combineReplayCounts(8, 12, 16, 32);
    LHOLO_CHECK(combined && combined->vertices == 20 && combined->capacity == 48);
    auto const minimumCapacity = combineReplayCounts(8, 12, 0, 0);
    LHOLO_CHECK(minimumCapacity && minimumCapacity->capacity == 20);
    LHOLO_CHECK(combineReplayCounts(intMaximum - 4, 4, 0, 0).has_value());
    LHOLO_CHECK(!combineReplayCounts(intMaximum - 4, 8, 0, 0));
    LHOLO_CHECK(!combineReplayCounts((std::numeric_limits<std::size_t>::max)(), 4, 0, 0));
    LHOLO_CHECK(!combineReplayCounts(4, 4, (std::numeric_limits<std::uint32_t>::max)(), 1));
}

void testProjectionCoordinateBounds() {
    auto const maximum = (std::numeric_limits<int>::max)();
    auto const minimum = (std::numeric_limits<int>::min)();
    LHOLO_CHECK((checkedRelativeBlockCell({10, -10, 30}, {1, 2, 3}, {4, 5, 6})
        == std::array<int, 3>{5, -17, 21}));
    LHOLO_CHECK(!checkedRelativeBlockCell({maximum, 0, 0}, {minimum + 16, 0, 0}, {0, 0, 0}));
    LHOLO_CHECK(!checkedRelativeBlockCell({minimum, 0, 0}, {maximum - 16, 0, 0}, {0, 0, 0}));
    LHOLO_CHECK((checkedRelativeBlockCell({maximum, 0, 0}, {maximum - 16, 0, 0}, {1, 0, 0})
        == std::array<int, 3>{15, 0, 0}));
    auto const upperChunk = checkedSubChunkBlockBounds({maximum / 16, 0, 0});
    LHOLO_CHECK(upperChunk && upperChunk->min[0] == maximum - 15
        && upperChunk->max[0] == static_cast<std::int64_t>(maximum) + 1);
    auto const lowerChunk = checkedSubChunkBlockBounds({minimum / 16, 0, 0});
    LHOLO_CHECK(lowerChunk && lowerChunk->min[0] == minimum);
    LHOLO_CHECK(!checkedSubChunkBlockBounds({maximum / 16 + 1, 0, 0}));
    LHOLO_CHECK(!checkedSubChunkBlockBounds({minimum / 16 - 1, 0, 0}));
    auto const grid = makeSectionGrid((std::numeric_limits<int>::max)(), 17, 16);
    LHOLO_CHECK(grid.has_value());
    if (grid) {
        LHOLO_CHECK(grid->x == 134217728);
        LHOLO_CHECK(grid->y == 2 && grid->z == 1);
        LHOLO_CHECK(!grid->denseCount(1U << 20));
    }
    auto const small = makeSectionGrid(17, 32, 1);
    LHOLO_CHECK(small && small->denseCount(4) == 4);
    LHOLO_CHECK(small && !small->denseCount(3));
    LHOLO_CHECK(!makeSectionGrid(0, 1, 1));
    LHOLO_CHECK(!makeSectionGrid(-1, 1, 1));
    auto const huge = makeSectionGrid((std::numeric_limits<int>::max)(),
        (std::numeric_limits<int>::max)(), (std::numeric_limits<int>::max)());
    LHOLO_CHECK(huge && !huge->denseCount((std::numeric_limits<std::uint64_t>::max)()));
    auto const ordinary = projectionRangeBox({-1.25f, 15.5f, 0}, 2.5f);
    LHOLO_CHECK(ordinary && ordinary->min == (std::array<std::int64_t, 3>{-5, 12, -3}));
    LHOLO_CHECK(ordinary && ordinary->max == (std::array<std::int64_t, 3>{1, 18, 3}));
    LHOLO_CHECK(!projectionRangeBox({(std::numeric_limits<float>::max)(), 0, 0}, 1));
    LHOLO_CHECK(!projectionRangeBox({2147483648.0f, 0, 0}, 1));
    auto const edge = projectionRangeBox({-2147483648.0f, 0, 0}, 64);
    LHOLO_CHECK(edge && edge->min[0] == (std::numeric_limits<int>::min)());
    LHOLO_CHECK(edge && edge->max[0] == -2147483584LL);
    LHOLO_CHECK(!projectionRangeBox({0, 0, 0}, 65));
    LHOLO_CHECK(!projectionRangeBox({0, 0, 0}, -1));
    LHOLO_CHECK(!projectionRangeBox({0, std::numeric_limits<float>::quiet_NaN(), 0}, 1));
    LHOLO_CHECK(checkedProjectionOrigin({-20, 0, 30}, {10, -10, -20}, {16, 16, 16}, 0)
        == (std::array<int, 3>{-10, -10, 10}));
    LHOLO_CHECK(!checkedProjectionOrigin({(std::numeric_limits<int>::max)(), 0, 0}, {1, 0, 0}, {1, 1, 1}, 0));
    LHOLO_CHECK(!checkedProjectionOrigin({(std::numeric_limits<int>::min)(), 0, 0}, {-1, 0, 0}, {1, 1, 1}, 0));
    LHOLO_CHECK(!checkedProjectionOrigin({0, 0, 0}, {0, 0, 0}, {1, 0, 1}, 0));
    auto const nearEdge = (std::numeric_limits<int>::max)() - 100;
    LHOLO_CHECK(checkedProjectionOrigin({nearEdge, 0, 0}, {}, {1, 1, 100}, 0));
    LHOLO_CHECK(!checkedProjectionOrigin({nearEdge, 0, 0}, {}, {1, 1, 100}, 1));
    LHOLO_CHECK(checkedBlockCell({-0.5f, 1.9f, -2.1f}) == (std::array<int, 3>{-1, 1, -3}));
    LHOLO_CHECK(!checkedBlockCell({2147483648.0f, 0, 0}));
    LHOLO_CHECK(!checkedBlockCell({-2147483648.0f, 0, 0}, 1));
    LHOLO_CHECK(!checkedBlockCell({0, std::numeric_limits<float>::quiet_NaN(), 0}));
    LHOLO_CHECK(checkedVoxelRayOrigin({0, 0, 0}, {0, 0, -1}, 6).has_value());
    LHOLO_CHECK(!checkedVoxelRayOrigin({0, 0, 0}, {}, 6));
    LHOLO_CHECK(!checkedVoxelRayOrigin({0, 0, 0}, {0, 0, 1}, -1));
    LHOLO_CHECK(!checkedVoxelRayOrigin({0, 0, 0}, {0, 0, 1}, std::numeric_limits<float>::infinity()));
    LHOLO_CHECK(!checkedVoxelRayOrigin({0, 0, 0}, {0, std::numeric_limits<float>::quiet_NaN(), 1}, 6));
    LoadedStructure hugeStructure;
    hugeStructure.sizeX = (std::numeric_limits<int>::max)();
    hugeStructure.sizeY = 1; hugeStructure.sizeZ = (std::numeric_limits<int>::max)();
    LHOLO_CHECK(expectBlockPos(inverseTransformStructurePosition(BlockPos{-2, 0, 0}, hugeStructure, 0, 1),
        0, 0, (std::numeric_limits<int>::max)()));
    LHOLO_CHECK(expectBlockPos(transformStructurePosition(BlockPos{0, 0, -2}, hugeStructure, 0, 1),
        (std::numeric_limits<int>::max)(), 0, 0));
}

void testLoadIntent() {
    lholo::structure::detail::LoadIntent intent;
    auto const oldAsync = intent.begin();
    auto const newSync = intent.begin();
    int published{};
    LHOLO_CHECK(intent.applyIfCurrent(newSync, [&] { published = 2; }));
    LHOLO_CHECK(!intent.applyIfCurrent(oldAsync, [&] { published = 1; }));
    LHOLO_CHECK(published == 2);
    intent.invalidateAndApply([&] { published = 0; });
    LHOLO_CHECK(!intent.applyIfCurrent(newSync, [&] { published = 2; }));
    LHOLO_CHECK(published == 0);

    // Hold a commit while another thread withdraws the structure. The final
    // state must be cleared even when invalidation races an admitted commit.
    auto const ticket = intent.begin();
    std::atomic_bool entered{}, release{};
    std::thread publisher([&] {
        intent.applyIfCurrent(ticket, [&] {
            entered.store(true, std::memory_order_release);
            entered.notify_all();
            release.wait(false, std::memory_order_acquire);
            published = 3;
        });
    });
    entered.wait(false, std::memory_order_acquire);
    std::thread withdrawer([&] { intent.invalidateAndApply([&] { published = 0; }); });
    release.store(true, std::memory_order_release);
    release.notify_all();
    publisher.join();
    withdrawer.join();
    LHOLO_CHECK(published == 0);
    LHOLO_CHECK(!intent.current(ticket));
}

void testStructureTransformConcurrency() {
    auto& session = lholo::structure::detail::StructureSession::getInstance();
    session.resetTransform();
    session.setRotation(-1);
    session.setMirror(100);
    LHOLO_CHECK(session.transform().rotation == 3 && session.transform().mirror == 2);
    session.resetTransform();
    std::atomic_int producers{2};
    std::atomic_bool coherent{true};
    auto writer = [&] {
        for (int count = 0; count < 10000; ++count) session.adjustOffsets(1, 1, 1);
        producers.fetch_sub(1, std::memory_order_release);
    };
    std::thread first(writer), second(writer);
    std::thread reader([&] {
        while (producers.load(std::memory_order_acquire)) {
            auto const transform = session.transform();
            if (transform.offsetX != transform.offsetY || transform.offsetY != transform.offsetZ) coherent = false;
        }
    });
    first.join(); second.join(); reader.join();
    LHOLO_CHECK(coherent.load());
    auto const final = session.transform();
    LHOLO_CHECK(final.offsetX == 20000 && final.offsetY == 20000 && final.offsetZ == 20000);
    session.resetTransform();
}

void testRenderCameraRead() {
    // 26.60 uses the typed SDK camera target, not an ABI offset.
    using lholo::render::validateCameraTarget;
    auto target=validateCameraTarget(Vec3{-1.5f,20.25f,1000.5f});
    LHOLO_CHECK(target && target->x==-1.5f
        && target->y==20.25f && target->z==1000.5f);
    LHOLO_CHECK(validateCameraTarget(Vec3{0.0f,0.0f,0.0f}).has_value());
    auto const nan=std::numeric_limits<float>::quiet_NaN();
    auto const inf=std::numeric_limits<float>::infinity();
    LHOLO_CHECK(!validateCameraTarget(Vec3{nan,0.0f,0.0f}));
    LHOLO_CHECK(!validateCameraTarget(Vec3{0.0f,inf,0.0f}));
    LHOLO_CHECK(!validateCameraTarget(Vec3{0.0f,0.0f,-inf}));
}
void testProjectionActivationRequests() {
    ProjectionActivationRequests requests;
    LHOLO_CHECK(!requests.consumeAnchor());
    requests.requestAnchor(1, 2, 3);
    requests.requestAnchor(-1, -2, -3);
    auto anchor = requests.consumeAnchor();
    LHOLO_CHECK(anchor && anchor->x == -1 && anchor->y == -2 && anchor->z == -3);
    LHOLO_CHECK(!requests.consumeAnchor());
    requests.requestAnchor(1, 2, 3);
    requests.cancelAnchorRequest();
    LHOLO_CHECK(!requests.consumeAnchor());
    requests.suspendForDimension(10, 1, {11, 12, 13});
    LHOLO_CHECK(requests.dimensionSuspended());
    LHOLO_CHECK(requests.prepareDimensionActivation(10, 2) == DimensionActivationStatus::Deferred);
    LHOLO_CHECK(!requests.consumeAnchor());
    LHOLO_CHECK(requests.prepareDimensionActivation(10, 1) == DimensionActivationStatus::Resuming);
    anchor = requests.consumeAnchor();
    LHOLO_CHECK(anchor && anchor->x == 11 && anchor->y == 12 && anchor->z == 13);
    LHOLO_CHECK(requests.dimensionSuspended());
    requests.requestAnchor(21, 22, 23);
    LHOLO_CHECK(requests.prepareDimensionActivation(20, 1) == DimensionActivationStatus::Ready);
    LHOLO_CHECK(!requests.dimensionSuspended());
    anchor = requests.consumeAnchor();
    LHOLO_CHECK(anchor && anchor->x == 21 && anchor->y == 22 && anchor->z == 23);

    std::atomic_int writers{2};
    std::atomic_bool coherent{true};
    auto writer = [&](int base) {
        for (int index = 1; index <= 10000; ++index) {
            auto const x = base + index;
            requests.requestAnchor(x, x * 2, -x);
        }
        writers.fetch_sub(1, std::memory_order_release);
    };
    std::thread first(writer, 0), second(writer, 10000);
    std::thread reader([&] {
        while (writers.load(std::memory_order_acquire)) {
            if (auto const value = requests.consumeAnchor(); value && (value->y != value->x * 2 || value->z != -value->x)) coherent = false;
        }
    });
    first.join(); second.join(); reader.join();
    LHOLO_CHECK(coherent.load());
    requests.cancelDimensionSuspension();
    requests.cancelAnchorRequest();
}

void testMeshDiagnosticGate() {
    MeshDiagnosticGate gate;
    LHOLO_CHECK(!gate.inspect(false, 0));
    int snapshots{};
    for (std::uint64_t frame = 0; frame < 600; ++frame) snapshots += gate.inspect(true, frame * 16);
    LHOLO_CHECK(snapshots == 10); // Previously 600 O(S) scans / 2400 log lines.
    LHOLO_CHECK(!gate.inspect(true, 9599));
    LHOLO_CHECK(gate.inspect(true, 10600));
    LHOLO_CHECK(!gate.inspect(false, 20000));
}

void testSectionBlockSnapshot() {
    std::vector<std::uint8_t> corrections(8193), actors(8193);
    for (std::size_t i = 0; i < corrections.size(); ++i) { corrections[i] = i % 5; actors[i] = i % 2; }
    SectionBlockSnapshot snapshot;
    snapshot.capture({8192, 4096, 0, 4095, 4096, 4097}, corrections, actors);
    LHOLO_CHECK(snapshot.size() == 5);
    // Includes both sides of a section boundary and a sparse distant cell.
    for (auto const i : {0U, 4095U, 4096U, 4097U, 8192U}) {
        auto const* value = snapshot.find(i);
        LHOLO_CHECK(value && value->correction == corrections[i] && value->actorRenderer == actors[i]);
    }
    LHOLO_CHECK(!snapshot.find(1) && !snapshot.find(8193));
    corrections[4096] = 4; actors[4096] = 1;
    LHOLO_CHECK(snapshot.find(4096)->correction == 1 && snapshot.find(4096)->actorRenderer == 0);
    snapshot.capture({1}, corrections, actors);
    LHOLO_CHECK(snapshot.size() == 1 && !snapshot.find(4096) && snapshot.find(1));
    bool rejected{};
    try { snapshot.capture({8193}, corrections, actors); } catch (std::out_of_range const&) { rejected = true; }
    LHOLO_CHECK(rejected);
}

void testSingleTaskWorker() {
    SingleTaskWorker worker;
    std::atomic_bool started{}, release{}, stopped{};
    std::atomic_int calls{};
    LHOLO_CHECK(worker.submit([&]() noexcept {
        started.store(true, std::memory_order_release);
        started.notify_all();
        release.wait(false, std::memory_order_acquire);
        ++calls;
    }));
    started.wait(false, std::memory_order_acquire);
    LHOLO_CHECK(!worker.submit([&]() noexcept { calls += 100; }));
    std::thread stopper([&] { worker.stop(); stopped = true; });
    LHOLO_CHECK(!stopped.load()); // Accepted work still holds native references.
    release.store(true, std::memory_order_release);
    release.notify_all();
    stopper.join();
    LHOLO_CHECK(stopped.load() && calls.load() == 1);
    LHOLO_CHECK(!worker.submit([&]() noexcept { ++calls; }));
    worker.stop();
    LHOLO_CHECK(calls.load() == 1);
    // Stop immediately after admission: pending work must also drain exactly once.
    SingleTaskWorker pending;
    LHOLO_CHECK(pending.submit([&]() noexcept { ++calls; }));
    pending.stop();
    LHOLO_CHECK(calls.load() == 2);
}

void testPersistentResultWorker() {
    using lholo::structure::detail::PersistentResultWorker;
    PersistentResultWorker<int> worker;
    std::atomic_bool started{}, release{};
    std::thread::id first, second;
    LHOLO_CHECK(worker.submit([&] {
        first = std::this_thread::get_id();
        started.store(true, std::memory_order_release);
        started.notify_all();
        release.wait(false, std::memory_order_acquire);
        return 11;
    }));
    started.wait(false, std::memory_order_acquire);
    LHOLO_CHECK(!worker.submit([] { return 100; }));
    release.store(true, std::memory_order_release);
    release.notify_all();
    while (worker.busy()) std::this_thread::yield();
    LHOLO_CHECK(!worker.submit([] { return 99; }));
    auto firstResult = worker.poll();
    LHOLO_CHECK(firstResult && *firstResult == 11);

    LHOLO_CHECK(worker.submit([&] { second = std::this_thread::get_id(); return 12; }));
    while (worker.busy()) std::this_thread::yield();
    auto secondResult = worker.poll();
    LHOLO_CHECK(secondResult && *secondResult == 12);
    LHOLO_CHECK(first == second && first != std::this_thread::get_id());

    LHOLO_CHECK(worker.submit([]() -> int { throw std::runtime_error("ledger failure"); }));
    while (worker.busy()) std::this_thread::yield();
    LHOLO_CHECK(!worker.submit([] { return 99; }));
    LHOLO_CHECK(worker.consumeFailed());
    LHOLO_CHECK(!worker.poll());
    LHOLO_CHECK(worker.submit([] { return 13; }));
    while (worker.busy()) std::this_thread::yield();
    auto recovered = worker.poll();
    LHOLO_CHECK(recovered && *recovered == 13 && !worker.consumeFailed());

    lholo::projection::MaterialPresence mask(4097);
    mask.set(4096,3);
    auto captured=mask;
    mask.set(4096,1);
    mask.set(0,2);
    LHOLO_CHECK(captured.at(0)==0 && captured.flatten().back()==3);
    LHOLO_CHECK(mask.at(0)==2 && mask.flatten().back()==1);
    namespace material = lholo::structure::detail::material;
    auto current = std::make_shared<material::Palette>();
    auto stale = std::make_shared<material::Palette>();
    material::Ledger ledger;
    ledger.live=true;
    auto key=ledger.key;
    LHOLO_CHECK(material::currentProgress(ledger,key));
    ++key.progressRevision;
    LHOLO_CHECK(!material::currentProgress(ledger,key));
    LHOLO_CHECK(material::sameScope(ledger.key,key));
    ledger.palette = stale;
    LHOLO_CHECK(!material::currentLedgerResult(ledger, current));
    ledger.palette = current;
    LHOLO_CHECK(material::currentLedgerResult(ledger, current));

    PersistentResultWorker<int> draining;
    std::atomic_bool drainStarted{}, drainRelease{}, drainStopped{};
    std::atomic_int calls{};
    LHOLO_CHECK(draining.submit([&] {
        drainStarted.store(true, std::memory_order_release);
        drainStarted.notify_all();
        drainRelease.wait(false, std::memory_order_acquire);
        ++calls;
        return 99;
    }));
    drainStarted.wait(false, std::memory_order_acquire);
    std::thread stopper([&] { draining.stop(); drainStopped = true; });
    LHOLO_CHECK(!drainStopped.load());
    drainRelease.store(true, std::memory_order_release);
    drainRelease.notify_all();
    stopper.join();
    LHOLO_CHECK(drainStopped.load() && calls.load() == 1);
    LHOLO_CHECK(!draining.busy() && !draining.poll());
}

void testWorkerTaskBoundary() {
    std::atomic_bool busy{true};
    int published{}, failures{};
    auto failure = [&]() noexcept { ++failures; };
    runWorkerTaskBoundary(busy, [] { return 42; }, [&](int value) { published = value; }, failure);
    LHOLO_CHECK(!busy && published == 42 && failures == 0);
    busy = true;
    runWorkerTaskBoundary(busy, []() -> int { throw std::runtime_error("task failure"); },
        [&](int value) { published = value; }, failure);
    LHOLO_CHECK(!busy && published == 42 && failures == 1);
    busy = true;
    runWorkerTaskBoundary(busy, [] { return 43; },
        [](int) { throw std::bad_alloc{}; }, failure);
    LHOLO_CHECK(!busy && published == 42 && failures == 2);
}

void testNativeCallbackBoundary() {
    int calls{}, failures{};
    char const* reported{};
    auto failure = [&](char const* reason) noexcept { ++failures; reported = reason; };
    LHOLO_CHECK(lholo::app::invokeNativeCallback([&] { ++calls; }, failure));
    LHOLO_CHECK(calls == 1 && failures == 0);
    std::string reason;
    auto stringFailure = [&](char const* message) noexcept {
        ++failures;
        // Test storage is reserved before entering the noexcept reporter.
        reason.assign(message);
    };
    reason.reserve(128);
    LHOLO_CHECK(!lholo::app::invokeNativeCallback([] { throw std::runtime_error("UI failure"); }, stringFailure));
    LHOLO_CHECK(reason == "UI failure" && failures == 1);
    LHOLO_CHECK(!lholo::app::invokeNativeCallback([] { throw 7; }, failure));
    LHOLO_CHECK(std::string_view{reported} == "unknown C++ exception" && failures == 2);
    std::array<int, 3> order{};
    int count{};
    LHOLO_CHECK(!lholo::app::invokeNativeCallback([&] {
        lholo::app::ScopeExit outer([&]() noexcept { order[count++] = 2; });
        lholo::app::ScopeExit inner([&]() noexcept { order[count++] = 1; });
        throw std::bad_alloc{};
    }, [&](char const*) noexcept { order[count++] = 3; }));
    LHOLO_CHECK((order == std::array<int, 3>{1, 2, 3}));
}

void testWorldEventInterest() {
    using namespace lholo::projection::detail;
    lholo::structure::LoadedStructure loaded;
    loaded.sizeX = 7; loaded.sizeY = 2; loaded.sizeZ = 5;
    loaded.regions = {{0, 0, 0, 3, 2, 5}, {5, 0, 1, 2, 1, 2}};
    std::array<int, 3> const origin{-33, -17, 47};
    for (int mirror = 0; mirror < 3; ++mirror) for (int rotation = 0; rotation < 4; ++rotation) {
        auto const interest = makeProjectionWorldEventInterest(loaded, origin, mirror, rotation);
        for (int x = -1; x <= 7; ++x) for (int y = -1; y <= 2; ++y) for (int z = -1; z <= 5; ++z) {
            bool const covered = y >= 0 && y < 2 && ((x >= 0 && x < 3 && z >= 0 && z < 5)
                || (x >= 5 && x < 7 && y == 0 && z >= 1 && z < 3));
            auto const transformed = transformStructurePosition(BlockPos{x, y, z}, loaded, mirror, rotation);
            std::array<int, 3> const world{origin[0] + transformed.x, origin[1] + transformed.y, origin[2] + transformed.z};
            LHOLO_CHECK(interest.contains(world) == covered);
            if (covered) {
                auto floorChunk = [](int cell) { return cell >= 0 ? cell / 16 : -((-cell + 15) / 16); };
                LHOLO_CHECK(interest.intersectsSubChunk({floorChunk(world[0]), floorChunk(world[1]), floorChunk(world[2])}));
            }
        }
        LHOLO_CHECK(!interest.contains({1000, 1000, 1000}));
        LHOLO_CHECK(!interest.intersectsSubChunk({INT_MAX, INT_MIN, INT_MAX}));
    }
}

void testInitializationTransaction() {
    int rollbacks{}, reports{};
    auto rollback = [&]() noexcept { ++rollbacks; };
    auto failure = [&](char const*) noexcept { ++reports; };
    LHOLO_CHECK(lholo::app::initializeWithRollback([] { return true; }, rollback, failure));
    LHOLO_CHECK(rollbacks == 0 && reports == 0);
    LHOLO_CHECK(!lholo::app::initializeWithRollback([] { return false; }, rollback, failure));
    LHOLO_CHECK(rollbacks == 1 && reports == 0);
    LHOLO_CHECK(!lholo::app::initializeWithRollback([]() -> bool {
        throw std::runtime_error("hook install failed");
    }, rollback, failure));
    LHOLO_CHECK(rollbacks == 2 && reports == 1);
    LHOLO_CHECK(!lholo::app::initializeWithRollback([]() -> bool { throw 42; }, rollback, failure));
    LHOLO_CHECK(rollbacks == 3 && reports == 2);
    LHOLO_CHECK(lholo::app::initializeWithRollback([] { return true; }, rollback, failure));
    LHOLO_CHECK(rollbacks == 3 && reports == 2);
}

void testFutureResult() {
    std::promise<int> failed;
    std::optional<std::future<int>> inFlight{failed.get_future()};
    failed.set_exception(std::make_exception_ptr(std::runtime_error("worker allocation failed")));
    bool reported{};
    try { (void)lholo::app::takeFutureResult(inFlight); }
    catch (std::runtime_error const& error) { reported = std::string_view{error.what()} == "worker allocation failed"; }
    LHOLO_CHECK(reported);
    LHOLO_CHECK(!inFlight); // A consumed failing future must not poison later ticks.
    std::promise<int> next;
    inFlight.emplace(next.get_future());
    next.set_value(42);
    LHOLO_CHECK(lholo::app::takeFutureResult(inFlight) == 42 && !inFlight);
}

void testMaterialHudAvailabilityRevision() {
    using namespace lholo::structure::detail;
    auto& state = StructureUiState::getInstance();
    state.replaceMaterialHudSnapshot(std::vector<MaterialRequirement>(1), {10});
    auto old = state.materialHudSnapshot();
    LHOLO_CHECK(state.setMaterialHudAvailability(old.revision, {20}, false));
    LHOLO_CHECK(state.materialHudSnapshot().available == std::vector<int>{20});
    LHOLO_CHECK(!state.materialHudSnapshot().availabilityComplete);
    LHOLO_CHECK(state.setMaterialHudAvailability(old.revision, {20}, true));
    LHOLO_CHECK(state.materialHudSnapshot().availabilityComplete);
    state.clearMaterialHud();
    LHOLO_CHECK(!state.setMaterialHudAvailability(old.revision, {99}));
    LHOLO_CHECK(state.materialHudSnapshot().available.empty());
    state.replaceMaterialHudSnapshot(std::vector<MaterialRequirement>(1), {30});
    old = state.materialHudSnapshot();
    state.replaceMaterialHudSnapshot(std::vector<MaterialRequirement>(1), {40});
    LHOLO_CHECK(!state.setMaterialHudAvailability(old.revision, {99}));
    LHOLO_CHECK(state.materialHudSnapshot().available == std::vector<int>{40});
    auto current = state.materialHudSnapshot();
    LHOLO_CHECK(!state.setMaterialHudAvailability(current.revision, {1, 2}));
    LHOLO_CHECK(state.materialHudSnapshot().available == std::vector<int>{40});
    state.clearMaterialHud();
}

void testMaterialHudPublicationRetirement() {
    using namespace lholo::structure::detail;
    auto& state = StructureUiState::getInstance();
    MaterialRequirement oldMaterial{};
    oldMaterial.displayName = "Old stone";
    oldMaterial.typeName = "minecraft:stone";
    oldMaterial.count = 5;
    MaterialRequirement newMaterial{};
    newMaterial.displayName = "New glass";
    newMaterial.typeName = "minecraft:glass";
    newMaterial.count = 7;
    for (int mode = 0; mode < 4; ++mode) {
        state.clearMaterials();
        auto const revision = state.materialHudRevision();
        std::promise<void> resume;
        auto go = resume.get_future();
        bool committed{};
        std::thread oldResult([&] {
            go.wait();
            committed = state.replaceMaterialHudSnapshot({oldMaterial}, {1}, revision);
        });
        switch (mode) {
        case 0: state.clearMaterialHud(); break;
        case 1: state.clearMaterials(); break;
        case 2: state.resetWorldSession(); break;
        case 3: state.replaceMaterialHudSnapshot({newMaterial}, {2}); break;
        }
        auto const current = state.materialHudView();
        resume.set_value();
        oldResult.join();
        LHOLO_CHECK(!committed);
        LHOLO_CHECK(state.materialHudView() == current);
        LHOLO_CHECK(state.replaceMaterialHudSnapshot({newMaterial}, {2}, state.materialHudRevision()));
        auto const fresh = state.materialHudView();
        LHOLO_CHECK(fresh && fresh->requirements[0].typeName == "minecraft:glass"
            && fresh->available == std::vector<int>{2});
    }
    state.clearMaterials();
}

void testMaterialHudImmutableView() {
    using namespace lholo::structure::detail;
    auto& state = StructureUiState::getInstance();
    state.clearMaterials();
    LHOLO_CHECK(!state.materialHudView());
    MaterialRequirement material{"Owned material name", {}, "minecraft:stone", "minecraft:stone", 100, 64};
    state.replaceMaterialHudSnapshot({material}, {10});
    auto original = state.materialHudView();
    LHOLO_CHECK(original && original == state.materialHudView() && original->ready);
    auto const* borrowedName = original->requirements[0].displayName.c_str();
    LHOLO_CHECK(state.setMaterialHudAvailability(original->revision, {20}));
    auto updated = state.materialHudView();
    LHOLO_CHECK(updated != original && updated->revision == original->revision);
    LHOLO_CHECK(original->available == std::vector<int>{10} && updated->available == std::vector<int>{20});
    auto copied = state.materialHudSnapshot();
    copied.requirements[0].displayName = "Independent value copy";
    LHOLO_CHECK(updated->requirements[0].displayName == "Owned material name");
    state.clearMaterials();
    LHOLO_CHECK(!state.materialHudView() && !state.setMaterialHudAvailability(original->revision, {30}));
    LHOLO_CHECK(std::string_view{borrowedName} == "Owned material name"
        && original->available == std::vector<int>{10});

    std::atomic_bool done{};
    std::atomic_bool consistent{true};
    std::atomic_size_t observations{};
    std::thread reader([&] {
        while (!done.load(std::memory_order_acquire)) {
            auto const view = state.materialHudView();
            if (!view) continue;
            if (!view->ready || view->requirements.size() != 1 || view->available.size() != 1
                || view->requirements[0].count != static_cast<std::uint64_t>(view->available[0])
                || view->requirements[0].displayName != std::to_string(view->available[0])) {
                consistent.store(false, std::memory_order_release);
            }
            observations.fetch_add(1, std::memory_order_release);
        }
    });
    for (int index = 1; index <= 1000; ++index) {
        material.displayName = std::to_string(index);
        material.count = static_cast<std::uint64_t>(index);
        state.replaceMaterialHudSnapshot({material}, {index});
        if (index == 1) {
            while (observations.load(std::memory_order_acquire) == 0) std::this_thread::yield();
        }
        if (index % 7 == 0) state.clearMaterialHud();
    }
    done.store(true, std::memory_order_release);
    reader.join();
    LHOLO_CHECK(observations.load() > 0 && consistent.load());
    LHOLO_CHECK(std::string_view{borrowedName} == "Owned material name");
    state.clearMaterials();
}

void testCaptureRequestsAndBounds() {
    using namespace lholo::structure::capture;
    using namespace lholo::structure::capture::detail;
    auto minInt = (std::numeric_limits<int>::min)();
    auto maxInt = (std::numeric_limits<int>::max)();
    LHOLO_CHECK((captureSize({3, 6, 9}, {-3, -6, -9}) == std::array<std::uint64_t, 3>{7, 13, 19}));
    LHOLO_CHECK(captureVolume({0, 0, 0}, {15, 15, 15}) == 4096);
    LHOLO_CHECK(captureBoundsSupported({-16, -64, -16}, {16, 100, 16}));
    LHOLO_CHECK(!captureBoundsSupported({minInt, 0, 0}, {minInt, 0, 0}));
    LHOLO_CHECK(!captureBoundsSupported({maxInt, 0, 0}, {maxInt, 0, 0}));
    LHOLO_CHECK(!captureVolume({minInt, minInt, minInt}, {maxInt, maxInt, maxInt}));
    LHOLO_CHECK(!captureBoundsSupported({minInt + 1, 0, 0}, {maxInt - 1, 0, 0}));
    LHOLO_CHECK(captureBoundsSupported({0, 0, 0}, {4095, 255, 62}));
    LHOLO_CHECK(!captureBoundsSupported({0, 0, 0}, {4095, 255, 63}));
    CaptureRequests requests;
    requests.requestPoint(PointSlot::First);
    requests.requestPoint(PointSlot::First);
    requests.requestPoint(PointSlot::Second);
    LHOLO_CHECK(requests.takePoints() == 3 && requests.takePoints() == 0);
    Draft first; first.first = Point{1, 2, 3}; first.second = Point{4, 5, 6};
    auto second = first; second.includeEntities = true;
    requests.requestExport(first, "first.mcstructure");
    requests.requestExport(second, "second.mcstructure");
    auto request = requests.takeExport();
    LHOLO_CHECK(request && request->draft == second && request->output == "second.mcstructure");
    LHOLO_CHECK(!requests.takeExport());
    requests.requestExport(first, "old-world.mcstructure");
    requests.requestPoint(PointSlot::First);
    auto const previous = requests.session();
    requests.resetSession();
    LHOLO_CHECK(requests.session() != previous && !requests.takeExport() && requests.takePoints() == 0);
    requests.requestExport(second, "new-world.mcstructure");
    request = requests.takeExport();
    LHOLO_CHECK(request && request->session == requests.session());
}

void testEpochFailure() {
    EpochFailure failure;
    auto const old = failure.token();
    LHOLO_CHECK(!failure.failed());
    failure.mark(old);
    LHOLO_CHECK(failure.failed());
    failure.advance();
    LHOLO_CHECK(!failure.failed());
    failure.mark(old);
    LHOLO_CHECK(!failure.failed());
    auto const current = failure.token();
    failure.mark(current);
    failure.mark(old);
    LHOLO_CHECK(failure.failed());
    failure.advance();
    auto const concurrent = failure.token();
    std::thread stale([&] { for (int i = 0; i < 10000; ++i) failure.mark(old); });
    std::thread latest([&] { for (int i = 0; i < 10000; ++i) failure.mark(concurrent); });
    stale.join(); latest.join();
    LHOLO_CHECK(failure.failed());
    failure.advance();
    LHOLO_CHECK(!failure.failed());
}

void testImGuiFrameRecovery() {
    auto* context = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {800.0f, 600.0f};
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels{};
    int width{}, height{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    int failures{};
    for (int cycle = 0; cycle < 10; ++cycle) {
        ImGui::NewFrame();
        LHOLO_CHECK(!lholo::app::invokeNativeCallback([&] {
            lholo::overlay::detail::ImGuiFrameRecovery recovery;
            ImGui::Begin("Aborted UI");
            ImGui::PushID(cycle);
            ImGui::PushStyleColor(ImGuiCol_Text, {1, 0, 0, 1});
            ImGui::BeginGroup();
            ImGui::BeginChild("child", {200, 200});
            if (ImGui::BeginTable("table", 2)) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted("before failure");
            }
            throw std::runtime_error("draw failed");
        }, [&](char const*) noexcept { ++failures; }));
        LHOLO_CHECK(!context->WithinFrameScope && context->CurrentWindowStack.Size == 0);
        LHOLO_CHECK(context->ColorStack.Size == 0 && context->GroupStack.Size == 0);
        LHOLO_CHECK(io.ConfigErrorRecoveryEnableAssert && io.ConfigErrorRecoveryEnableDebugLog
            && io.ConfigErrorRecoveryEnableTooltip);
        // The next real frame must be usable after each aborted draw.
        ImGui::NewFrame();
        {
            lholo::overlay::detail::ImGuiFrameRecovery recovery;
            ImGui::Begin("Next UI");
            ImGui::TextUnformatted("recovered");
            ImGui::End();
            ImGui::Render();
        }
        LHOLO_CHECK(ImGui::GetDrawData() && ImGui::GetDrawData()->Valid);
    }
    LHOLO_CHECK(failures == 10);
    ImGui::DestroyContext(context);
}

struct TestUv {
    float x{};
    float y{};
};

struct TestPosition {
    float x{};
    float y{};
    float z{};
};

bool nearlyEqual(float lhs, float rhs) {
    return std::abs(lhs - rhs) < 0.00001f;
}

void testNativeLiquidUvRemap() {
    NativeLiquidAtlasRect const atlas{0.25f, 0.5f, 0.5f, 0.75f};
    auto checkUv = [](TestUv const& uv, float u, float v) {
        LHOLO_CHECK(nearlyEqual(uv.x, u));
        LHOLO_CHECK(nearlyEqual(uv.y, v));
    };

    std::array<TestUv, 4> normal{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
    LHOLO_CHECK(remapNativeLiquidUvToAtlas(std::span{normal}, atlas));
    checkUv(normal[0], 0.25f, 0.5f);
    checkUv(normal[1], 0.5f, 0.5f);
    checkUv(normal[2], 0.5f, 0.75f);
    checkUv(normal[3], 0.25f, 0.75f);

    std::array<TestUv, 4> reversedU{{{1, 0}, {0, 0}, {0, 1}, {1, 1}}};
    LHOLO_CHECK(remapNativeLiquidUvToAtlas(std::span{reversedU}, atlas));
    checkUv(reversedU[0], 0.5f, 0.5f);
    checkUv(reversedU[1], 0.25f, 0.5f);
    checkUv(reversedU[2], 0.25f, 0.75f);
    checkUv(reversedU[3], 0.5f, 0.75f);

    std::array<TestUv, 4> reversedV{{{0, 1}, {1, 1}, {1, 0}, {0, 0}}};
    LHOLO_CHECK(remapNativeLiquidUvToAtlas(std::span{reversedV}, atlas));
    checkUv(reversedV[0], 0.25f, 0.75f);
    checkUv(reversedV[1], 0.5f, 0.75f);
    checkUv(reversedV[2], 0.5f, 0.5f);
    checkUv(reversedV[3], 0.25f, 0.5f);

    std::array<TestUv, 4> arbitrary{{{-2, 10}, {6, 10}, {6, 14}, {-2, 14}}};
    LHOLO_CHECK(remapNativeLiquidUvToAtlas(std::span{arbitrary}, atlas));
    checkUv(arbitrary[0], 0.25f, 0.5f);
    checkUv(arbitrary[2], 0.5f, 0.75f);

    std::array<TestUv, 4> degenerate{{{4, 4}, {4, 4}, {4, 4}, {4, 4}}};
    LHOLO_CHECK(remapNativeLiquidUvToAtlas(std::span{degenerate}, atlas));
    checkUv(degenerate[0], 0.25f, 0.5f);
    checkUv(degenerate[1], 0.5f, 0.5f);
    checkUv(degenerate[2], 0.5f, 0.75f);
    checkUv(degenerate[3], 0.25f, 0.75f);

    auto const extreme = (std::numeric_limits<float>::max)();
    std::array<TestUv, 4> wideSource{{{-extreme, -extreme}, {extreme, -extreme},
        {extreme, extreme}, {-extreme, extreme}}};
    LHOLO_CHECK(remapNativeLiquidUvToAtlas(std::span{wideSource}, atlas));
    checkUv(wideSource[0], 0.25f, 0.5f);
    checkUv(wideSource[1], 0.5f, 0.5f);
    checkUv(wideSource[2], 0.5f, 0.75f);
    checkUv(wideSource[3], 0.25f, 0.75f);
    std::array<TestUv, 4> wideDestination{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
    LHOLO_CHECK(remapNativeLiquidUvToAtlas(std::span{wideDestination},
        NativeLiquidAtlasRect{-extreme, -extreme, extreme, extreme}));
    checkUv(wideDestination[0], -extreme, -extreme);
    checkUv(wideDestination[1], extreme, -extreme);
    checkUv(wideDestination[2], extreme, extreme);
    checkUv(wideDestination[3], -extreme, extreme);

    auto invalidAtlasUvs = normal;
    LHOLO_CHECK(!remapNativeLiquidUvToAtlas(
        std::span{invalidAtlasUvs}, NativeLiquidAtlasRect{0.5f, 0.5f, 0.5f, 0.75f}
    ));
    auto nonFinite = normal;
    nonFinite[2].x = std::numeric_limits<float>::infinity();
    LHOLO_CHECK(!remapNativeLiquidUvToAtlas(std::span{nonFinite}, atlas));
    std::array<TestUv, 3> incompleteQuad{{{0, 0}, {1, 0}, {1, 1}}};
    LHOLO_CHECK(!remapNativeLiquidUvToAtlas(std::span{incompleteQuad}, atlas));
}

void testGlassLiquidFaceOrder() {
    using namespace lholo::projection::detail;
    // This is the original upstream ed9944f failure: the back glass, water
    // and front glass must interleave, not submit as two material families.
    std::vector<ProjectionTransparentFaceKey> faces{
        {{0,0,-1},0},{{0,0,-3},1},{{0,0,-2},2}
    };
    LHOLO_CHECK(projectionTransparentOrder(faces,{0,0,-1})
        == (std::vector<std::uint32_t>{1,2,0}));
    LHOLO_CHECK(projectionTransparentOrder(faces,{0,0,1})
        == (std::vector<std::uint32_t>{0,2,1}));
    faces={{{0,0,-1},2},{{0,0,-1},1}};
    LHOLO_CHECK(projectionTransparentOrder(faces,{0,0,-1})
        == (std::vector<std::uint32_t>{1,0}));
    std::array<std::array<float,3>,4> fullFace{{
        {1,0,0},{1,1,0},{1,1,1},{1,0,1}
    }};
    LHOLO_CHECK(projectionUnitFaceNeighbor(fullFace,{0,0,0})
        == (std::array<int,3>{1,0,0}));
    fullFace[2][2]=0.5f;
    LHOLO_CHECK(!projectionUnitFaceNeighbor(fullFace,{0,0,0}));
}
void testPraxisCompatLiquidColor() {
    auto const expect = [](std::uint32_t source, PraxisCompatRgba8 expected) {
        auto const derived = applyPraxisCompatMissingAbgr(source);
        LHOLO_CHECK(unpackAbgr(derived) == expected);
        LHOLO_CHECK(unpackAbgr(derived).alpha == 0xFFU);
    };

    // ExistingCurrent first normalizes native RGB by max intensity, then mixes
    // the Missing tint. White, gray, black, and the <=1/255 threshold all
    // intentionally converge to the same opaque candidate.
    expect(packAbgr({255, 255, 255, 17}), {197, 234, 255, 255});
    expect(packAbgr({128, 128, 128, 64}), {197, 234, 255, 255});
    expect(packAbgr({0, 0, 0, 0}), {197, 234, 255, 255});
    expect(packAbgr({1, 1, 1, 1}), {197, 234, 255, 255});
    expect(packAbgr({255, 0, 0, 128}), {197, 111, 133, 255});
    expect(packAbgr({0, 255, 0, 128}), {74, 234, 133, 255});
    expect(packAbgr({0, 0, 255, 128}), {74, 111, 255, 255});
    expect(packAbgr({2, 1, 0, 9}), {197, 173, 133, 255});

    auto const nativeWhite = packAbgr({255, 255, 255, 255});
    auto const waterSeed = selectPraxisCompatLiquidColorSeed(nativeWhite, true);
    LHOLO_CHECK(waterSeed.waterSeedApplied);
    LHOLO_CHECK(unpackAbgr(waterSeed.packed) == PraxisWaterColorSeed);
    LHOLO_CHECK(
        unpackAbgr(applyPraxisCompatMissingAbgr(waterSeed.packed))
        == (PraxisCompatRgba8{108, 175, 255, 255})
    );
    auto const waterFinal = applyPraxisCompatLiquidAlpha(
        applyPraxisCompatMissingAbgr(waterSeed.packed),
        true
    );
    LHOLO_CHECK(
        unpackAbgr(waterFinal) == (PraxisCompatRgba8{108, 175, 255, 160})
    );

    // The one-byte white tolerance accepts native rounding noise. Water that
    // already carries meaningful RGB and every lava vertex stay canonical.
    auto const nearWhite = selectPraxisCompatLiquidColorSeed(
        packAbgr({254, 255, 254, 17}),
        true
    );
    LHOLO_CHECK(nearWhite.waterSeedApplied);
    auto const tintedWater = packAbgr({253, 255, 255, 99});
    auto const tintedResult = selectPraxisCompatLiquidColorSeed(tintedWater, true);
    LHOLO_CHECK(!tintedResult.waterSeedApplied);
    LHOLO_CHECK(tintedResult.packed == tintedWater);
    auto const lavaResult = selectPraxisCompatLiquidColorSeed(nativeWhite, false);
    LHOLO_CHECK(!lavaResult.waterSeedApplied);
    LHOLO_CHECK(lavaResult.packed == nativeWhite);
    auto const lavaDerived = applyPraxisCompatMissingAbgr(lavaResult.packed);
    auto const lavaFinal = applyPraxisCompatLiquidAlpha(lavaDerived, false);
    LHOLO_CHECK(PraxisLavaDerivedAlpha == 176);
    LHOLO_CHECK(unpackAbgr(lavaFinal).alpha == PraxisLavaDerivedAlpha);
    LHOLO_CHECK((lavaFinal & 0x00FFFFFFU) == (lavaDerived & 0x00FFFFFFU));
    LHOLO_CHECK(unpackAbgr(applyLiquidProjectionOpacity(lavaFinal, 0.5F)).alpha == 88);
    LHOLO_CHECK(unpackAbgr(applyLiquidProjectionOpacity(lavaFinal, 0.F)).alpha == 0);
    LHOLO_CHECK(unpackAbgr(applyLiquidProjectionOpacity(lavaFinal, 1.F)).alpha == 176);
    // Proxy and native replay share the same fluid-specific alpha contract.
    auto const fallbackLava = applyLiquidProjectionOpacity(
        applyPraxisCompatLiquidAlpha(0xFF1080FFU, false), 0.5F);
    auto const fallbackWater = applyLiquidProjectionOpacity(
        applyPraxisCompatLiquidAlpha(0xFFE6B333U, true), 0.5F);
    LHOLO_CHECK(unpackAbgr(fallbackLava).alpha == 88);
    LHOLO_CHECK(unpackAbgr(fallbackWater).alpha == 80);
}

void testNativeLiquidInternalFaceCull() {
    using Quad = std::array<TestPosition, 4>;
    auto const append = [](std::vector<TestPosition>& positions, Quad const& quad) {
        positions.insert(positions.end(), quad.begin(), quad.end());
    };
    auto const positiveX = Quad{{
        {1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}
    }};
    auto const negativeX = Quad{{
        {1, 0, 0}, {1, 0, 1}, {1, 1, 1}, {1, 1, 0}
    }};

    // 1. A unique pair on the same plane with opposite winding is removed.
    std::vector<TestPosition> opposite;
    append(opposite, positiveX);
    append(opposite, negativeX);
    auto result = buildNativeLiquidInternalFaceCullMask(
        std::span<TestPosition const>{opposite}
    );
    LHOLO_CHECK(result.valid);
    LHOLO_CHECK(result.facePairs == 1U);
    LHOLO_CHECK(result.removedVertices() == 8U);
    LHOLO_CHECK(result.removeQuads[0] == 1U && result.removeQuads[1] == 1U);

    std::array<std::uint8_t, 8> sameLiquid{};
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{opposite},
        NativeLiquidFullFaceTolerance, std::span<std::uint8_t const>{sameLiquid});
    LHOLO_CHECK(result.valid && result.facePairs == 1);
    std::array<std::uint8_t, 8> waterLava{0, 0, 0, 0, 1, 1, 1, 1};
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{opposite},
        NativeLiquidFullFaceTolerance, std::span<std::uint8_t const>{waterLava});
    LHOLO_CHECK(result.valid && result.removedVertices() == 0);
    sameLiquid[3] = 1; // Ambiguous mixed-kind quad retains its native geometry.
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{opposite},
        NativeLiquidFullFaceTolerance, std::span<std::uint8_t const>{sameLiquid});
    LHOLO_CHECK(result.valid && result.removedVertices() == 0);
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{opposite},
        NativeLiquidFullFaceTolerance, std::span<std::uint8_t const>{waterLava}.first(7));
    LHOLO_CHECK(!result.valid);
    auto incomplete = positiveX;
    incomplete[3] = incomplete[2]; // Bounds still cover a unit face, but one corner is absent.
    std::vector<TestPosition> incompletePair;
    append(incompletePair, incomplete);
    std::swap(incomplete[1], incomplete[2]);
    append(incompletePair, incomplete);
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{incompletePair});
    LHOLO_CHECK(result.valid && result.removedVertices() == 0);
    auto crossed = positiveX;
    std::swap(crossed[2], crossed[3]);
    std::vector<TestPosition> crossedPair;
    append(crossedPair, crossed);
    std::swap(crossed[1], crossed[2]);
    append(crossedPair, crossed);
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{crossedPair});
    LHOLO_CHECK(result.valid && result.removedVertices() == 0);
    auto farPositive = positiveX, farNegative = negativeX;
    for (auto& point : farPositive) point.x = 1.0e20f;
    for (auto& point : farNegative) point.x = 2.0e20f;
    std::vector<TestPosition> farPair;
    append(farPair, farPositive); append(farPair, farNegative);
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{farPair});
    LHOLO_CHECK(result.valid && result.removedVertices() == 0);

    // 2. Same-facing duplicates may be intentional overlays and remain.
    std::vector<TestPosition> sameFacing;
    append(sameFacing, positiveX);
    append(sameFacing, positiveX);
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{sameFacing});
    LHOLO_CHECK(result.valid && result.facePairs == 0U);

    // 3. A single exposed face remains. Add a non-candidate so the aggregate
    // still satisfies the minimum two-quad contract.
    auto const partialX = Quad{{
        {1, 0, 0}, {1, 0.5F, 0}, {1, 0.5F, 1}, {1, 0, 1}
    }};
    std::vector<TestPosition> exposed;
    append(exposed, positiveX);
    append(exposed, partialX);
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{exposed});
    LHOLO_CHECK(result.valid && result.facePairs == 0U);

    // 4. Partial-height liquid sides are never unit full-face candidates.
    std::vector<TestPosition> partial;
    append(partial, partialX);
    auto reversedPartial = partialX;
    std::reverse(reversedPartial.begin(), reversedPartial.end());
    append(partial, reversedPartial);
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{partial});
    LHOLO_CHECK(result.valid && result.facePairs == 0U);

    // 5. Sloped liquid geometry is not axis-aligned and remains.
    auto const sloped = Quad{{
        {1, 0, 0}, {1.1F, 1, 0}, {1.1F, 1, 1}, {1, 0, 1}
    }};
    std::vector<TestPosition> slopes;
    append(slopes, sloped);
    auto reversedSlope = sloped;
    std::reverse(reversedSlope.begin(), reversedSlope.end());
    append(slopes, reversedSlope);
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{slopes});
    LHOLO_CHECK(result.valid && result.facePairs == 0U);

    // 6. Matching unit faces emitted by adjacent cells are removed on another
    // axis and at a non-origin block boundary.
    auto const positiveZ = Quad{{
        {3, 4, 7}, {4, 4, 7}, {4, 5, 7}, {3, 5, 7}
    }};
    auto const negativeZ = Quad{{
        {3, 4, 7}, {3, 5, 7}, {4, 5, 7}, {4, 4, 7}
    }};
    std::vector<TestPosition> adjacent;
    append(adjacent, positiveZ);
    append(adjacent, negativeZ);
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{adjacent});
    LHOLO_CHECK(result.valid && result.facePairs == 1U);

    // The same typed matcher operates after aggregate assembly, so a pair on
    // the canonical 16-block section boundary is eligible as one global pair.
    auto const sectionBoundaryPositive = Quad{{
        {16, 2, 3}, {16, 3, 3}, {16, 3, 4}, {16, 2, 4}
    }};
    auto const sectionBoundaryNegative = Quad{{
        {16, 2, 3}, {16, 2, 4}, {16, 3, 4}, {16, 3, 3}
    }};
    std::vector<TestPosition> sectionBoundary;
    append(sectionBoundary, sectionBoundaryPositive);
    append(sectionBoundary, sectionBoundaryNegative);
    result = buildNativeLiquidInternalFaceCullMask(
        std::span<TestPosition const>{sectionBoundary}
    );
    LHOLO_CHECK(result.valid && result.facePairs == 1U);

    // 7. Normal tessellation noise inside the Praxis tolerance still pairs.
    auto withinPositive = positiveX;
    auto withinNegative = negativeX;
    for (auto& vertex : withinPositive) {
        vertex.x += 0.001F;
        vertex.y -= 0.001F;
        vertex.z += 0.001F;
    }
    for (auto& vertex : withinNegative) {
        vertex.x += 0.001F;
        vertex.y -= 0.001F;
        vertex.z += 0.001F;
    }
    std::vector<TestPosition> withinTolerance;
    append(withinTolerance, withinPositive);
    append(withinTolerance, withinNegative);
    result = buildNativeLiquidInternalFaceCullMask(
        std::span<TestPosition const>{withinTolerance}
    );
    LHOLO_CHECK(result.valid && result.facePairs == 1U);

    // 8. A plane beyond tolerance from an integer boundary is retained.
    auto outsidePositive = positiveX;
    auto outsideNegative = negativeX;
    for (auto& vertex : outsidePositive) vertex.x += 0.004F;
    for (auto& vertex : outsideNegative) vertex.x += 0.004F;
    std::vector<TestPosition> outsideTolerance;
    append(outsideTolerance, outsidePositive);
    append(outsideTolerance, outsideNegative);
    result = buildNativeLiquidInternalFaceCullMask(
        std::span<TestPosition const>{outsideTolerance}
    );
    LHOLO_CHECK(result.valid && result.facePairs == 0U);

    // 9. A malformed non-quad stream fails closed.
    std::array<TestPosition, 7> malformed{};
    result = buildNativeLiquidInternalFaceCullMask(std::span<TestPosition const>{malformed});
    LHOLO_CHECK(!result.valid && result.removeQuads.empty());

    // 10. Every enabled typed stream must match the position vertex count.
    std::array<std::size_t, 5> matchingFields{8U, 8U, 0U, 8U, 0U};
    std::array<std::size_t, 5> mismatchedFields{8U, 8U, 7U, 8U, 0U};
    LHOLO_CHECK(nativeLiquidPerVertexFieldCountsMatch(8U, matchingFields));
    LHOLO_CHECK(!nativeLiquidPerVertexFieldCountsMatch(8U, mismatchedFields));
}

void testLayoutRules() {
    LHOLO_CHECK(isVanillaSaplingType("minecraft:oak_sapling"));
    LHOLO_CHECK(isVanillaSaplingType("minecraft:dark_oak_sapling"));
    LHOLO_CHECK(isVanillaSaplingType("minecraft:bamboo_sapling"));
    LHOLO_CHECK(!isVanillaSaplingType("minecraft:oak_log"));
    LHOLO_CHECK(!isVanillaSaplingType("minecraft:flower_pot"));
    LHOLO_CHECK(!isVanillaSaplingType("example:oak_sapling"));

    LHOLO_CHECK(getProjectionMirror(0) == Mirror::None);
    LHOLO_CHECK(getProjectionMirror(1) == Mirror::Z);
    LHOLO_CHECK(getProjectionMirror(2) == Mirror::X);
    LHOLO_CHECK(getProjectionMirror(9) == Mirror::None);

    LHOLO_CHECK(getProjectionRotation(0) == Rotation::None);
    LHOLO_CHECK(getProjectionRotation(1) == Rotation::Clockwise90);
    LHOLO_CHECK(getProjectionRotation(2) == Rotation::Clockwise180);
    LHOLO_CHECK(getProjectionRotation(3) == Rotation::CounterClockwise90);
    LHOLO_CHECK(getProjectionRotation(4) == Rotation::None);
    LHOLO_CHECK(getProjectionRotation(5) == Rotation::Clockwise90);
    LHOLO_CHECK(getProjectionRotation(-1) == Rotation::CounterClockwise90);

    LoadedStructure loaded;
    loaded.sizeX = 4;
    loaded.sizeY = 3;
    loaded.sizeZ = 5;
    LoadedStructure::RenderBlock const entry{1, 2, 3, nullptr, nullptr, nullptr};

    LHOLO_CHECK(expectBlockPos(transformStructurePosition(entry, loaded, 0, 0), 1, 2, 3));
    LHOLO_CHECK(expectBlockPos(transformStructurePosition(entry, loaded, 1, 0), 2, 2, 3));
    LHOLO_CHECK(expectBlockPos(transformStructurePosition(entry, loaded, 2, 0), 1, 2, 1));
    LHOLO_CHECK(expectBlockPos(transformStructurePosition(entry, loaded, 0, 1), 1, 2, 1));
    LHOLO_CHECK(expectBlockPos(transformStructurePosition(entry, loaded, 0, 2), 2, 2, 1));
    LHOLO_CHECK(expectBlockPos(transformStructurePosition(entry, loaded, 0, 3), 3, 2, 2));
    LHOLO_CHECK(expectBlockPos(transformStructurePosition(entry, loaded, 1, 1), 1, 2, 2));

    for (int mirror = 0; mirror <= 2; ++mirror) {
        for (int rotation = 0; rotation < 4; ++rotation) {
            for (int x = 0; x < loaded.sizeX; ++x) {
                for (int z = 0; z < loaded.sizeZ; ++z) {
                    BlockPos const local{x, 1, z};
                    auto const transformed = transformStructurePosition(
                        local, loaded, mirror, rotation
                    );
                    auto const restored = inverseTransformStructurePosition(
                        transformed, loaded, mirror, rotation
                    );
                    LHOLO_CHECK(expectBlockPos(restored, x, 1, z));
                }
            }
        }
    }

    loaded.regions = {
        {0, 0, 0, 2, 3, 2},
        {3, 0, 3, 1, 1, 2},
    };
    LHOLO_CHECK(isStructureCellCovered(loaded, BlockPos{1, 2, 1}));
    LHOLO_CHECK(isStructureCellCovered(loaded, BlockPos{3, 0, 4}));
    LHOLO_CHECK(!isStructureCellCovered(loaded, BlockPos{2, 0, 2}));
    LHOLO_CHECK(!isStructureCellCovered(loaded, BlockPos{4, 0, 4}));

    using lholo::structure::LayerAxis;
    using lholo::structure::LayerDisplayMode;
    LHOLO_CHECK(lholo::structure::layerAxisFromInt(-1) == LayerAxis::Y);
    LHOLO_CHECK(lholo::structure::layerAxisFromInt(99) == LayerAxis::Material);
    LHOLO_CHECK(lholo::structure::layerDisplayModeFromInt(-1) == LayerDisplayMode::All);
    LHOLO_CHECK(lholo::structure::layerDisplayModeFromInt(99) == LayerDisplayMode::FromCurrent);
    LHOLO_CHECK(lholo::structure::toInt(LayerAxis::Material) == 2);
    LHOLO_CHECK(lholo::structure::toInt(LayerDisplayMode::FromCurrent) == 3);
    LHOLO_CHECK(isLayerVisible(3, LayerDisplayMode::All, 0));
    LHOLO_CHECK(!isLayerVisible(3, LayerDisplayMode::Single, 2));
    LHOLO_CHECK(isLayerVisible(2, LayerDisplayMode::Single, 2));
    LHOLO_CHECK(isLayerVisible(2, LayerDisplayMode::UpToCurrent, 3));
    LHOLO_CHECK(!isLayerVisible(4, LayerDisplayMode::UpToCurrent, 3));
    LHOLO_CHECK(isLayerVisible(4, LayerDisplayMode::FromCurrent, 3));
    LHOLO_CHECK(!isLayerVisible(2, LayerDisplayMode::FromCurrent, 3));
    LHOLO_CHECK(isLayerVisible(0, LayerDisplayMode::All, 0, 2, -1, LayerAxis::Material));
    LHOLO_CHECK(isLayerVisible(0, LayerDisplayMode::Single, 2, 2, -1, LayerAxis::Material));
    LHOLO_CHECK(!isLayerVisible(0, LayerDisplayMode::Single, 1, 2, -1, LayerAxis::Material));
    LHOLO_CHECK(isLayerVisible(0, LayerDisplayMode::UpToCurrent, 2, 1, 3, LayerAxis::Material));
    LHOLO_CHECK(!isLayerVisible(0, LayerDisplayMode::UpToCurrent, 2, 3, 4, LayerAxis::Material));
    LHOLO_CHECK(isLayerVisible(0, LayerDisplayMode::FromCurrent, 3, -1, 3, LayerAxis::Material));
    LHOLO_CHECK(!isLayerVisible(0, LayerDisplayMode::FromCurrent, 2, 1, 1, LayerAxis::Material));
    LHOLO_CHECK(isLayerVisible(0, LayerDisplayMode::All, 0, -1, -1, LayerAxis::Material));
    LHOLO_CHECK(!isLayerVisible(0, LayerDisplayMode::Single, 0, -1, -1, LayerAxis::Material));

    LHOLO_CHECK(renderBucketFor(BlockRenderLayer::RenderlayerOpaque) == RenderBucket::Opaque);
    LHOLO_CHECK(renderBucketFor(BlockRenderLayer::RenderlayerSeasonsOpaque) == RenderBucket::Opaque);
    LHOLO_CHECK(renderBucketFor(BlockRenderLayer::RenderlayerBlend) == RenderBucket::Blend);
    LHOLO_CHECK(renderBucketFor(BlockRenderLayer::RenderlayerBlendToOpaque) == RenderBucket::Blend);
    LHOLO_CHECK(renderBucketFor(BlockRenderLayer::RenderlayerAlphatestSingleSide) == RenderBucket::AlphaOneSided);
    LHOLO_CHECK(renderBucketFor(BlockRenderLayer::RenderlayerAlphatest) == RenderBucket::Alpha);
    LHOLO_CHECK(renderBucketFor(BlockRenderLayer::RenderlayerDoubleSided) == RenderBucket::Alpha);

    // Praxis appearance contract: preserve native RGB/AO, multiply native
    // alpha, and leave alpha zero transparent.
    LHOLO_CHECK(applyGhostAppearanceAbgr(0xFF563412U, 0.5f) == 0x7F563412U);
    LHOLO_CHECK(applyGhostAppearanceAbgr(0x80563412U, 0.5f) == 0x40563412U);
    LHOLO_CHECK(applyGhostAppearanceAbgr(0x00563412U, 0.5f) == 0x00563412U);
    LHOLO_CHECK(applyGhostAppearanceAbgr(0xFF563412U, 0.0f) == 0x00563412U);
    LHOLO_CHECK(applyGhostAppearanceAbgr(0xFF563412U, 1.0f) == 0xFF563412U);
    LHOLO_CHECK(applyGhostAppearanceAbgr(0xFF804020U, 1.0f, 1.0f) == 0xFF803618U);
}

void testProgress() {
    initializePublishedBuildProgress(100);
    auto progress = getPublishedBuildProgress();
    LHOLO_CHECK(progress.total == 100);
    LHOLO_CHECK(progress.visibleTotal == 100);
    LHOLO_CHECK(progress.placed == 0);

    publishPlacedProgress(120);
    progress = getPublishedBuildProgress();
    LHOLO_CHECK(progress.placed == 100);

    publishVisibleProgress(60, 80);
    publishErrorProgress(130, 5, 140);
    progress = getPublishedBuildProgress();
    LHOLO_CHECK(progress.visiblePlaced == 60);
    LHOLO_CHECK(progress.visibleTotal == 80);
    LHOLO_CHECK(progress.wrongType == 100);
    LHOLO_CHECK(progress.wrongState == 5);
    LHOLO_CHECK(progress.extra == 140);

    resetPublishedBuildProgress();
    progress = getPublishedBuildProgress();
    LHOLO_CHECK(progress.total == 0);
    LHOLO_CHECK(progress.placed == 0);
    LHOLO_CHECK(progress.visibleTotal == 0);

    initializePublishedBuildProgress(50);
    publishVisibleProgress(40, 30);
    progress = getPublishedBuildProgress();
    LHOLO_CHECK(progress.visiblePlaced == 30);
    LHOLO_CHECK(progress.total == 50);

    resetPublishedBuildProgressCounts();
    progress = getPublishedBuildProgress();
    LHOLO_CHECK(progress.total == 50);
    LHOLO_CHECK(progress.placed == 0);
    LHOLO_CHECK(progress.wrongType == 0);
    LHOLO_CHECK(progress.wrongState == 0);
    LHOLO_CHECK(progress.extra == 0);
}

void testAtomicOutput() {
    wchar_t uniquePath[MAX_PATH]{};
    auto const directory = std::filesystem::temp_directory_path();
    auto const created = GetTempFileNameW(directory.c_str(), L"LHO", 0, uniquePath);
    LHOLO_CHECK(created != 0);
    if (!created) return;
    std::filesystem::path const destination{uniquePath};
    lholo::app::ScopeExit cleanup([&]() noexcept { DeleteFileW(destination.c_str()); });
    { std::ofstream file(destination, std::ios::binary); file << "original"; }
    auto read = [&] {
        std::ifstream file(destination, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>{file}, {});
    };
    std::filesystem::path staging;
    LHOLO_CHECK(!lholo::io::writeOutputAtomically(destination, [&](auto const& temporary) {
        staging = temporary;
        std::ofstream file(temporary, std::ios::binary); file << "partial";
        return false;
    }));
    LHOLO_CHECK(read() == "original" && !std::filesystem::exists(staging.parent_path()));
    bool rejected{};
    try {
        (void)lholo::io::writeOutputAtomically(destination, [&](auto const& temporary) -> bool {
            staging = temporary;
            std::ofstream file(temporary, std::ios::binary); file << "partial";
            throw std::runtime_error("native writer failed");
        });
    } catch (std::runtime_error const&) { rejected = true; }
    LHOLO_CHECK(rejected && read() == "original" && !std::filesystem::exists(staging.parent_path()));
    auto const lock = CreateFileW(destination.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    LHOLO_CHECK(lock != INVALID_HANDLE_VALUE);
    if (lock != INVALID_HANDLE_VALUE) {
        rejected = false;
        try {
            (void)lholo::io::writeOutputAtomically(destination, [&](auto const& temporary) {
                staging = temporary;
                std::ofstream file(temporary, std::ios::binary); file << "replacement"; file.close();
                return static_cast<bool>(file);
            });
        } catch (std::system_error const&) { rejected = true; }
        CloseHandle(lock);
        LHOLO_CHECK(rejected && read() == "original" && !std::filesystem::exists(staging.parent_path()));
    }
    LHOLO_CHECK(lholo::io::writeOutputAtomically(destination, [&](auto const& temporary) {
        staging = temporary;
        std::ofstream file(temporary, std::ios::binary); file << "complete"; file.close();
        return static_cast<bool>(file);
    }));
    LHOLO_CHECK(read() == "complete" && !std::filesystem::exists(staging.parent_path()));
}

void testComparisonSettings() {
    wchar_t owned[MAX_PATH]{};
    LHOLO_CHECK(GetTempFileNameW(std::filesystem::temp_directory_path().c_str(), L"LHC", 0, owned) != 0);
    if (!owned[0]) return;
    std::filesystem::path const path{owned};
    lholo::settings::Settings settings;
    auto const inf = std::numeric_limits<float>::infinity();
    for (float bad : {std::numeric_limits<float>::quiet_NaN(), inf, -inf}) {
        settings.comparisonStrength = bad;
        settings.correctionOutlineWidth = bad;
        lholo::settings::saveSettingsFile(path, settings);
        lholo::settings::Settings loaded;
        LHOLO_CHECK(lholo::settings::loadSettingsFile(path, loaded));
        LHOLO_CHECK(loaded.comparisonStrength == 1.f && loaded.correctionOutlineWidth == 1.f);
    }
    for (auto const& values : {std::pair{-10.f,-10.f}, std::pair{10.f,10.f}, std::pair{1.7f,6.25f}}) {
        settings.comparisonStrength = values.first;
        settings.correctionOutlineWidth = values.second;
        lholo::settings::saveSettingsFile(path, settings);
        lholo::settings::Settings loaded;
        LHOLO_CHECK(lholo::settings::loadSettingsFile(path, loaded));
        LHOLO_CHECK(loaded.comparisonStrength == normalizeComparisonStrength(values.first));
        LHOLO_CHECK(loaded.correctionOutlineWidth == normalizeCorrectionOutlineWidth(values.second));
    }
    for (auto const json : {
        R"({"version":13,"comparisonStrength":null,"correctionOutlineWidth":"invalid","lastStructurePath":"preserved"})",
        R"({"version":13,"comparisonStrength":1e100,"correctionOutlineWidth":-1e100,"lastStructurePath":"preserved"})",
        R"({"version":13,"lastStructurePath":"preserved"})"}) {
        { std::ofstream output(path, std::ios::trunc); output << json; }
        lholo::settings::Settings loaded;
        LHOLO_CHECK(lholo::settings::loadSettingsFile(path, loaded));
        LHOLO_CHECK(loaded.comparisonStrength == 1.f && loaded.correctionOutlineWidth == 1.f);
        LHOLO_CHECK(loaded.lastStructurePath == "preserved");
    }
    std::error_code error;
    std::filesystem::remove(path, error);
}

void testSharedPlacementOrigin() {
    using namespace lholo::structure;
    // This is the recorded position from the upload, intentionally far from
    // any possible local player feet. It must survive persistence unchanged.
    Cell const uploadedOrigin{12345, 72, -8142};
    auto const atUpload = schematic::makePlacementAt(
        7, "example.litematic", uploadedOrigin, 1, 3, 2);
    LHOLO_CHECK(atUpload.has_value());
    if (!atUpload) return;
    LHOLO_CHECK(atUpload->origin.x == 12345);
    LHOLO_CHECK(atUpload->origin.y == 72);
    LHOLO_CHECK(atUpload->origin.z == -8142);
    LHOLO_CHECK(atUpload->dimension == 1);
    LHOLO_CHECK(atUpload->rotation == 3 && atUpload->mirror == 2);
    PlacementDocument document;
    document.placements.push_back(*atUpload);
    document.selected = 7;
    auto const restored = decodePlacements(encodePlacements(document));
    auto const* selected = selectedPlacement(restored);
    LHOLO_CHECK(selected != nullptr);
    if (selected) LHOLO_CHECK(*selected == *atUpload);
    LHOLO_CHECK(!schematic::makePlacementAt(1, "a.mcstructure", Cell{30000001, 64, 0}, 0, 0, 0));
    LHOLO_CHECK(!schematic::makePlacementAt(1, "a.mcstructure", uploadedOrigin, 0, 4, 0));
    LHOLO_CHECK(!schematic::makePlacementAt(1, "a.mcstructure", uploadedOrigin, 0, 0, 3));
    LHOLO_CHECK(!schematic::makePlacementAt(0, "a.mcstructure", uploadedOrigin, 0, 0, 0));
}

void testBundledDefaultConfig() {
    auto const bundled = std::filesystem::path{"config.default.json"};
    std::ifstream input(bundled, std::ios::binary);
    LHOLO_CHECK(input.good());
    if (!input) return;

    std::string const original{
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>{}};
    auto const expected = nlohmann::json::parse(original);
    LHOLO_CHECK(expected.is_object() && expected.size() == 92);
    LHOLO_CHECK(expected.at("fastRestriction")==0 && expected.at("fastRetain")==false);
    LHOLO_CHECK(expected.value("version", 0) == 14);
    // The multi-placement values are safe only because the persisted route
    // defaults to Off; they are never consulted by ordinary Easy Place.
    LHOLO_CHECK(expected.value("placementMode", -1) == 0);
    LHOLO_CHECK(expected.value("easyPlaceMaxPerTick", 0) == 4);
    LHOLO_CHECK(expected.value("easyPlaceColumnDepth", 0) == 4);
    LHOLO_CHECK(expected.value("toggleEasyPlaceMultiHotkey", -1) == 0);
    LHOLO_CHECK(expected.value("lastStructurePath", std::string{"not-empty"}).empty());
    LHOLO_CHECK(expected.value("savedStructurePath", std::string{"not-empty"}).empty());

    wchar_t temporaryPath[MAX_PATH]{};
    if (!GetTempFileNameW(std::filesystem::temp_directory_path().c_str(),
                          L"LHD", 0, temporaryPath)) {
        LHOLO_CHECK(false);
        return;
    }
    std::filesystem::path const destination{temporaryPath};
    std::error_code cleanupError;
    std::filesystem::remove(destination, cleanupError);
    LHOLO_CHECK(lholo::settings::installDefaultSettingsIfMissing(destination, bundled));
    std::ifstream installed(destination, std::ios::binary);
    std::string const installedBytes{
        std::istreambuf_iterator<char>(installed), std::istreambuf_iterator<char>{}};
    installed.close();
    LHOLO_CHECK(installedBytes == original);

    // Never overwrite a player's existing or custom preferences.
    LHOLO_CHECK(!lholo::settings::installDefaultSettingsIfMissing(destination, bundled));
    std::ifstream preserved(destination, std::ios::binary);
    std::string const preservedBytes{
        std::istreambuf_iterator<char>(preserved), std::istreambuf_iterator<char>{}};
    preserved.close();
    LHOLO_CHECK(preservedBytes == original);
    std::filesystem::remove(destination, cleanupError);

    // With no shipped template, the original Settings{} fallback remains.
    LHOLO_CHECK(!lholo::settings::installDefaultSettingsIfMissing(
        destination, bundled.parent_path() / "missing-LHolo-default.json"));
    LHOLO_CHECK(!std::filesystem::exists(destination));

    // The freshly generated fallback must still agree with every setting
    // explicitly supplied in the bundled template; schema additions are okay.
    lholo::settings::saveSettingsFile(destination, lholo::settings::Settings{});
    std::ifstream fallbackInput(destination);
    auto const generated = nlohmann::json::parse(fallbackInput);
    fallbackInput.close();
    for (auto it = expected.begin(); it != expected.end(); ++it) {
        bool const present = generated.contains(it.key());
        LHOLO_CHECK(present);
        if (present) LHOLO_CHECK(generated[it.key()] == it.value());
    }
    std::filesystem::remove(destination, cleanupError);
}

void testSettingsStore() {
    wchar_t uniquePath[MAX_PATH]{};
    auto const tempDirectory = std::filesystem::temp_directory_path();
    auto const created = GetTempFileNameW(tempDirectory.c_str(), L"LHT", 0, uniquePath);
    LHOLO_CHECK(created != 0);
    if (!created) return;
    std::filesystem::path const path{uniquePath}; // Only this test owns this file.
    std::error_code error;
    std::filesystem::remove(path, error);

    lholo::settings::Settings settings;
    LHOLO_CHECK(settings.language == "ja_JP");
    LHOLO_CHECK(settings.guiHotkey == VK_INSERT);
    LHOLO_CHECK(settings.guiHotkeyModifiers == 0);
    LHOLO_CHECK(settings.toggleManualHotkey == 0);
    LHOLO_CHECK(settings.toggleManualHotkeyModifiers == 0);
    LHOLO_CHECK(settings.toggleEasyPlaceHotkey == 0);
    LHOLO_CHECK(settings.toggleRangePlaceHotkey == 0);
    LHOLO_CHECK(settings.toggleEasyPlaceMultiHotkey == 0);
    LHOLO_CHECK(settings.toggleEasyPlaceMultiHotkeyModifiers == 0);
    LHOLO_CHECK(settings.placementMode == 0);
    LHOLO_CHECK(settings.easyPlaceMaxPerTick == 4);
    LHOLO_CHECK(settings.fastRestriction==0 && !settings.fastRetain);
    settings.fastRestriction=3;
    settings.fastRetain=true;
    LHOLO_CHECK(settings.easyPlaceColumnDepth == 4);
    LHOLO_CHECK(settings.projectionOffsetWheelEnabled);
    LHOLO_CHECK(settings.projectionOffsetModifiers == 2);
    settings.language = "en_US";
    settings.uiScale = 1.25f;
    LHOLO_CHECK(settings.comparisonStrength == 1.f && settings.correctionOutlineWidth == 1.f);
    settings.comparisonStrength = 1.6f;
    settings.correctionOutlineWidth = 4.5f;
    settings.guiHotkey = 'L';
    settings.guiHotkeyModifiers = 1;
    settings.toggleManualHotkey = 'R';
    settings.toggleManualHotkeyModifiers = 0;
    settings.toggleEasyPlaceHotkey = 'E';
    settings.toggleEasyPlaceHotkeyModifiers = 1;
    settings.toggleRangePlaceHotkey = 'G';
    settings.toggleRangePlaceHotkeyModifiers = 2;
    settings.toggleEasyPlaceMultiHotkey = 'H';
    settings.toggleEasyPlaceMultiHotkeyModifiers = 4;
    settings.placementMode = static_cast<int>(lholo::place::PlacementMode::Range);
    settings.projectionOffsetWheelEnabled = false;
    settings.projectionOffsetModifiers = 6;
    settings.directMenuHotkeys = {'P','F','V','M'};
    settings.directMenuHotkeyModifiers = {1,2,4,7};
    settings.hudShowProjectedBlockName = false;
    settings.hudShowExtraBlocks = false;
    settings.autoPlacementBreakCooldownSeconds = 27;
    LHOLO_CHECK(settings.manualPlacementAllowedItems.empty());
    settings.manualPlacementAllowedItems = {" dirt ", "minecraft:scaffolding", "minecraft:dirt"};
    settings.correctionSeeThrough = true;
    settings.materialHudEnabled = true;
    settings.materialHudPosition = 3;
    settings.clientOnlyGrabEnabled = true;
    settings.clientOnlyGrabModifiers = 5;
    settings.moveHotkeys[4] = 0x57; // W
    settings.hasSavedProjection = true;
    settings.savedAnchorX = 12;
    settings.savedAnchorZ = -34;
    lholo::settings::saveSettingsFile(path, settings);
    {
        std::ifstream saved(path);
        std::ostringstream contents;
        contents << saved.rdbuf();
        LHOLO_CHECK(contents.str().find("\"version\": 14") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"language\": \"en_US\"") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"altWheelOffsetEnabled\": false") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"projectionOffsetModifiers\": 6") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"moveUpHotkey\": 87") != std::string::npos);
        // The axis-era move key names are gone from new files; they are only
        // read as a fallback (see the legacy config below).
        LHOLO_CHECK(contents.str().find("moveXMinusHotkey") == std::string::npos);
        LHOLO_CHECK(contents.str().find("moveYPlusHotkey") == std::string::npos);
        LHOLO_CHECK(contents.str().find("\"toggleManualHotkey\": 82") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"toggleManualHotkeyModifiers\": 0") != std::string::npos);
        // The easy/range toggle bindings are a supported feature again and are
        // written under their explicit names.
        LHOLO_CHECK(contents.str().find("\"toggleEasyPlaceHotkey\": 69") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"toggleEasyPlaceHotkeyModifiers\": 1") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"toggleRangePlaceHotkey\": 71") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"toggleRangePlaceHotkeyModifiers\": 2") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"toggleEasyPlaceMultiHotkey\": 72") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"toggleEasyPlaceMultiHotkeyModifiers\": 4") != std::string::npos);
        LHOLO_CHECK(contents.str().find("\"placementMode\": 2") != std::string::npos);
    }

    lholo::settings::Settings loaded;
    LHOLO_CHECK(lholo::settings::loadSettingsFile(path, loaded));
    LHOLO_CHECK(loaded.language == "en_US");
    LHOLO_CHECK(loaded.fastRestriction==3 && loaded.fastRetain);
    LHOLO_CHECK(loaded.uiScale == 1.25f);
    LHOLO_CHECK(loaded.comparisonStrength == 1.6f && loaded.correctionOutlineWidth == 4.5f);
    LHOLO_CHECK(loaded.guiHotkey == 'L');
    LHOLO_CHECK(loaded.guiHotkeyModifiers == 1);
    LHOLO_CHECK(loaded.toggleManualHotkey == 'R');
    LHOLO_CHECK(loaded.toggleManualHotkeyModifiers == 0);
    LHOLO_CHECK(loaded.toggleEasyPlaceHotkey == 'E');
    LHOLO_CHECK(loaded.toggleEasyPlaceHotkeyModifiers == 1);
    LHOLO_CHECK(loaded.toggleRangePlaceHotkey == 'G');
    LHOLO_CHECK(loaded.toggleRangePlaceHotkeyModifiers == 2);
    LHOLO_CHECK(loaded.toggleEasyPlaceMultiHotkey == 'H');
    LHOLO_CHECK(loaded.toggleEasyPlaceMultiHotkeyModifiers == 4);
    LHOLO_CHECK(loaded.placementMode == static_cast<int>(lholo::place::PlacementMode::Range));
    LHOLO_CHECK(loaded.directMenuHotkeys == settings.directMenuHotkeys);
    LHOLO_CHECK(loaded.directMenuHotkeyModifiers == settings.directMenuHotkeyModifiers);
    LHOLO_CHECK(!loaded.hudShowProjectedBlockName);
    LHOLO_CHECK(!loaded.hudShowExtraBlocks);
    LHOLO_CHECK(loaded.autoPlacementBreakCooldownSeconds == 27);
    LHOLO_CHECK(loaded.manualPlacementAllowedItems
        == (std::vector<std::string>{"minecraft:dirt", "minecraft:scaffolding"}));
    LHOLO_CHECK(loaded.correctionSeeThrough);
    LHOLO_CHECK(loaded.materialHudEnabled);
    LHOLO_CHECK(loaded.materialHudPosition == 3);
    LHOLO_CHECK(!loaded.projectionOffsetWheelEnabled);
    LHOLO_CHECK(loaded.projectionOffsetModifiers == 6);
    LHOLO_CHECK(loaded.clientOnlyGrabEnabled && loaded.clientOnlyGrabConfigured);
    LHOLO_CHECK(loaded.clientOnlyGrabModifiers == 5);
    LHOLO_CHECK(loaded.moveHotkeys[4] == 0x57);
    LHOLO_CHECK(loaded.hasSavedProjection);
    LHOLO_CHECK(loaded.savedAnchorX == 12);
    LHOLO_CHECK(loaded.savedAnchorZ == -34);

    auto readBytes = [](std::filesystem::path const& source) {
        std::ifstream input(source, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    auto const original = readBytes(path);
    auto badEncoding = settings;
    badEncoding.lastStructurePath = std::string(1, static_cast<char>(0xFF));
    bool rejectedEncoding{};
    try { lholo::settings::saveSettingsFile(path, badEncoding); }
    catch (...) { rejectedEncoding = true; }
    LHOLO_CHECK(rejectedEncoding);
    LHOLO_CHECK(readBytes(path) == original);

    // A late type error must not publish the early fields of a parsed file.
    {
        std::ofstream malformed(path, std::ios::trunc);
        malformed << R"({"version":13,"lastStructurePath":"changed","savedStructurePath":false})";
    }
    auto preserved = settings;
    bool rejectedParse{};
    try { (void)lholo::settings::loadSettingsFile(path, preserved); }
    catch (...) { rejectedParse = true; }
    LHOLO_CHECK(rejectedParse);
    LHOLO_CHECK(preserved.lastStructurePath == settings.lastStructurePath);
    LHOLO_CHECK(preserved.language == settings.language && preserved.uiScale == settings.uiScale);
    LHOLO_CHECK(lholo::settings::settingsLoadStatus()
        == lholo::settings::SettingsLoadStatus::Invalid);
    auto const malformedBytes = readBytes(path);
    bool rejectedOverwrite{};
    try { lholo::settings::saveSettingsFile(path, settings); }
    catch (...) { rejectedOverwrite = true; }
    LHOLO_CHECK(rejectedOverwrite);
    LHOLO_CHECK(readBytes(path) == malformedBytes);

    // A future schema is rejected before applying any field and is equally
    // protected from an automatic shutdown/menu save.
    {
        std::ofstream future(path, std::ios::trunc);
        future << "{\"version\":" << (lholo::settings::kSettingsSchemaVersion + 1)
               << ",\"lastStructurePath\":\"future\"}";
    }
    auto const futureBytes = readBytes(path);
    bool rejectedFuture{};
    try { (void)lholo::settings::loadSettingsFile(path, preserved); }
    catch (...) { rejectedFuture = true; }
    LHOLO_CHECK(rejectedFuture);
    LHOLO_CHECK(lholo::settings::settingsLoadStatus()
        == lholo::settings::SettingsLoadStatus::UnsupportedVersion);
    LHOLO_CHECK(preserved.lastStructurePath == settings.lastStructurePath);
    rejectedOverwrite = false;
    try { lholo::settings::saveSettingsFile(path, settings); }
    catch (...) { rejectedOverwrite = true; }
    LHOLO_CHECK(rejectedOverwrite);
    LHOLO_CHECK(readBytes(path) == futureBytes);

    // Recovery is explicit; it is not inferred from elapsed time or a save.
    lholo::settings::approveSettingsRecoveryAfterLoadFailure();
    lholo::settings::saveSettingsFile(path, settings);
    auto const locked = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    LHOLO_CHECK(locked != INVALID_HANDLE_VALUE);
    if (locked != INVALID_HANDLE_VALUE) {
        bool rejectedWrite{};
        try { lholo::settings::saveSettingsFile(path, loaded); }
        catch (...) { rejectedWrite = true; }
        LHOLO_CHECK(rejectedWrite);
        CloseHandle(locked);
        LHOLO_CHECK(readBytes(path) == original);
    }

    // An unreadable config blocks only that path. An unrelated destination
    // remains writable, and recovery is explicit for the failed path.
    auto unreadablePath = path;
    unreadablePath += L".unreadable-directory";
    std::filesystem::remove_all(unreadablePath, error);
    LHOLO_CHECK(std::filesystem::create_directory(unreadablePath, error));
    bool rejectedUnreadable{};
    try { (void)lholo::settings::loadSettingsFile(unreadablePath, preserved); }
    catch (...) { rejectedUnreadable = true; }
    LHOLO_CHECK(rejectedUnreadable);
    LHOLO_CHECK(lholo::settings::settingsLoadStatus()
        == lholo::settings::SettingsLoadStatus::Unreadable);
    rejectedOverwrite = false;
    try { lholo::settings::saveSettingsFile(unreadablePath, settings); }
    catch (...) { rejectedOverwrite = true; }
    LHOLO_CHECK(rejectedOverwrite);
    auto unrelatedPath = path;
    unrelatedPath += L".unrelated";
    bool savedUnrelated{};
    try { lholo::settings::saveSettingsFile(unrelatedPath, settings); savedUnrelated = true; }
    catch (...) {}
    LHOLO_CHECK(savedUnrelated);
    std::filesystem::remove(unrelatedPath, error);
    LHOLO_CHECK(readBytes(path) == original);
    std::filesystem::remove_all(unreadablePath, error);
    lholo::settings::approveSettingsRecoveryAfterLoadFailure();

    wchar_t relativePath[MAX_PATH]{};
    auto const currentDirectory = std::filesystem::current_path();
    auto const relativeCreated = GetTempFileNameW(currentDirectory.c_str(), L"LHT", 0, relativePath);
    LHOLO_CHECK(relativeCreated != 0);
    if (relativeCreated) {
        std::filesystem::path const ownedRelative{relativePath};
        bool savedRelative{};
        try { lholo::settings::saveSettingsFile(ownedRelative.filename(), settings); savedRelative = true; }
        catch (...) {}
        LHOLO_CHECK(savedRelative && readBytes(ownedRelative) == original);
        std::filesystem::remove(ownedRelative, error);
    }

    // Existing configs keep their preference when the old, narrower
    // block-entity label migrates to the projected-block label.
    {
        std::ofstream legacy(path, std::ios::trunc);
        legacy << R"({"version":12,"language":"zh_CN","guiHotkey":77,"guiHotkeyModifiers":2,"hudShowBlockEntity":false,"toggleManualHotkey":82,"toggleEasyHotkey":70,"toggleRangeHotkey":89,"moveXMinusHotkey":65,"moveXMinusHotkeyModifiers":2,"moveYPlusHotkey":87})";
    }
    lholo::settings::Settings migrated;
    LHOLO_CHECK(lholo::settings::loadSettingsFile(path, migrated));
    LHOLO_CHECK(!migrated.hudShowProjectedBlockName);
    LHOLO_CHECK(migrated.hudShowExtraBlocks);
    LHOLO_CHECK(migrated.autoPlacementBreakCooldownSeconds == 10);
    LHOLO_CHECK(migrated.manualPlacementAllowedItems.empty());
    LHOLO_CHECK(!migrated.correctionSeeThrough);
    LHOLO_CHECK(!migrated.materialHudEnabled);
    LHOLO_CHECK(!migrated.clientOnlyGrabEnabled && !migrated.clientOnlyGrabConfigured);
    LHOLO_CHECK(migrated.materialHudPosition == 3);
    // The upstream schema-12 defaults migrate to this fork's Japanese/Insert defaults.
    LHOLO_CHECK(migrated.language == "ja_JP");
    LHOLO_CHECK(migrated.guiHotkey == VK_INSERT);
    LHOLO_CHECK(migrated.guiHotkeyModifiers == 0);
    // The historic manual/easy/range toggle bindings are accepted when they are
    // still present in an older config: schema 12 already wrote the short
    // "toggleEasyHotkey"/"toggleRangeHotkey" names as fallbacks.
    LHOLO_CHECK(migrated.toggleManualHotkey == 'R');
    LHOLO_CHECK(migrated.toggleManualHotkeyModifiers == 0);
    LHOLO_CHECK(migrated.toggleEasyPlaceHotkey == 70);
    LHOLO_CHECK(migrated.toggleEasyPlaceHotkeyModifiers == 0);
    LHOLO_CHECK(migrated.toggleRangePlaceHotkey == 89);
    LHOLO_CHECK(migrated.toggleRangePlaceHotkeyModifiers == 0);
    // A file predating the high-speed key has no binding and cannot select the
    // high-speed mode by accident.
    LHOLO_CHECK(migrated.toggleEasyPlaceMultiHotkey == 0);
    LHOLO_CHECK(migrated.toggleEasyPlaceMultiHotkeyModifiers == 0);
    // The selected mode is new in schema 14: a legacy file has no mode and
    // must default to Off instead of arming an arbitrary route.
    LHOLO_CHECK(migrated.placementMode == static_cast<int>(lholo::place::PlacementMode::Off));
    // Likewise, a config written before the wheel switch existed keeps the
    // gesture enabled with its historic Alt modifier, so upgrading never
    // silently changes input behavior.
    LHOLO_CHECK((migrated.directMenuHotkeys == std::array<int,4>{}));
    LHOLO_CHECK((migrated.directMenuHotkeyModifiers == std::array<int,4>{}));
    LHOLO_CHECK(migrated.projectionOffsetWheelEnabled);
    LHOLO_CHECK(migrated.projectionOffsetModifiers == 2);
    // Move bindings survive the rename of the move slots from world axes to
    // view-relative directions: the old key names are still read as a fallback.
    LHOLO_CHECK(migrated.moveHotkeys[0] == 65);
    LHOLO_CHECK(migrated.moveHotkeyModifiers[0] == 2);
    LHOLO_CHECK(migrated.moveHotkeys[4] == 87);

    // Schema 13 already persisted the explicit toggle fields. It had no mode
    // field, so upgrading still defaults the route to Off while preserving the
    // bindings and a valid Alt-containing wheel chord.
    {
        std::ofstream schema13(path, std::ios::trunc);
        schema13 << R"({"version":13,"toggleEasyPlaceHotkey":70,"toggleEasyPlaceHotkeyModifiers":1,"toggleRangePlaceHotkey":89,"projectionOffsetModifiers":6})";
    }
    lholo::settings::Settings schema13;
    LHOLO_CHECK(lholo::settings::loadSettingsFile(path, schema13));
    LHOLO_CHECK(schema13.placementMode == static_cast<int>(lholo::place::PlacementMode::Off));
    LHOLO_CHECK(schema13.toggleEasyPlaceHotkey == 70);
    LHOLO_CHECK(schema13.toggleEasyPlaceHotkeyModifiers == 1);
    LHOLO_CHECK(schema13.toggleRangePlaceHotkey == 89);
    LHOLO_CHECK(schema13.projectionOffsetModifiers == 6);
    {
        std::ofstream explicitMode(path, std::ios::trunc);
        explicitMode << R"({"version":14,"placementMode":3,"projectionOffsetModifiers":3})";
    }
    lholo::settings::Settings explicitMode;
    LHOLO_CHECK(lholo::settings::loadSettingsFile(path, explicitMode));
    LHOLO_CHECK(explicitMode.placementMode == static_cast<int>(lholo::place::PlacementMode::Manual));
    LHOLO_CHECK(explicitMode.projectionOffsetModifiers == 3);
    {
        std::ofstream fastMode(path, std::ios::trunc);
        fastMode << R"({"version":14,"placementMode":4,"toggleEasyPlaceMultiHotkey":72})";
    }
    lholo::settings::Settings fastMode;
    LHOLO_CHECK(lholo::settings::loadSettingsFile(path, fastMode));
    LHOLO_CHECK(fastMode.placementMode == static_cast<int>(lholo::place::PlacementMode::EasyMulti));
    LHOLO_CHECK(fastMode.toggleEasyPlaceMultiHotkey == 72);
    // The reverse migration is deliberately conservative: a prior file with
    // ordinary Easy selected plus burst/depth values stays ordinary; it is not
    // upgraded to the high-speed mode without a new explicit user choice.
    {
        std::ofstream legacyBurst(path, std::ios::trunc);
        legacyBurst << R"({"version":14,"placementMode":1,"easyPlaceMaxPerTick":4,"easyPlaceColumnDepth":4})";
    }
    lholo::settings::Settings legacyBurst;
    LHOLO_CHECK(lholo::settings::loadSettingsFile(path, legacyBurst));
    LHOLO_CHECK(legacyBurst.placementMode == static_cast<int>(lholo::place::PlacementMode::Easy));
    LHOLO_CHECK(legacyBurst.easyPlaceMaxPerTick == 4);
    LHOLO_CHECK(legacyBurst.fastRestriction==0 && !legacyBurst.fastRetain);
    LHOLO_CHECK(legacyBurst.easyPlaceColumnDepth == 4);
    LHOLO_CHECK(legacyBurst.toggleEasyPlaceMultiHotkey == 0);

    {
        std::ofstream invalidLanguage(path, std::ios::trunc);
        invalidLanguage << R"({"language":1})";
    }
    lholo::settings::Settings invalid;
    LHOLO_CHECK(lholo::settings::loadSettingsFile(path, invalid));
    LHOLO_CHECK(invalid.language == "ja_JP");

    // Invalid mode/modifier values fall back safely instead of arming an
    // unknown route or a wheel chord without Alt.
    for (auto const* invalidMode : {
             R"({"placementMode":9,"projectionOffsetModifiers":1})",
             R"({"placementMode":-1,"projectionOffsetModifiers":4})",
             R"({"placementMode":9,"projectionOffsetModifiers":8})"}) {
        {
            std::ofstream bad(path, std::ios::trunc);
            bad << invalidMode;
        }
        lholo::settings::Settings rejectedMode;
        rejectedMode.placementMode = static_cast<int>(lholo::place::PlacementMode::Easy);
        rejectedMode.projectionOffsetModifiers = 6;
        LHOLO_CHECK(lholo::settings::loadSettingsFile(path, rejectedMode));
        LHOLO_CHECK(rejectedMode.placementMode
            == static_cast<int>(lholo::place::PlacementMode::Easy));
        LHOLO_CHECK(rejectedMode.projectionOffsetModifiers == 6);
    }

    {
        auto disabled = lholo::settings::Settings{};
        disabled.projectionOffsetModifiers = 0;
        disabled.clientOnlyGrabModifiers = 0;
        lholo::settings::saveSettingsFile(path, disabled);
        auto restored = lholo::settings::Settings{};
        LHOLO_CHECK(lholo::settings::loadSettingsFile(path, restored));
        LHOLO_CHECK(restored.projectionOffsetModifiers == 0);
        LHOLO_CHECK(restored.clientOnlyGrabModifiers == 0);
    }

    // An invalid exception list never grants a partial exemption and does not
    // prevent unrelated, valid preferences from loading.
    for (auto const* badList : {"true", "\"minecraft:dirt\"", "[\"dirt\",4]", "[\"dirt\",\"*\"]"}) {
        {
            std::ofstream bad(path, std::ios::trunc);
            bad << "{\"placementRadius\":2,\"manualPlacementAllowedItems\":" << badList << "}";
        }
        lholo::settings::Settings rejected;
        rejected.manualPlacementAllowedItems = {"minecraft:scaffolding"};
        LHOLO_CHECK(lholo::settings::loadSettingsFile(path, rejected));
        LHOLO_CHECK(rejected.manualPlacementAllowedItems.empty());
        LHOLO_CHECK(rejected.placementRadius == 2);
    }

    lholo::settings::Settings missing;
    std::filesystem::remove(path, error);
    LHOLO_CHECK(!lholo::settings::loadSettingsFile(path, missing));
    std::filesystem::remove(path, error);
}

void testSettingsCurrentKeyPriority() {
    wchar_t uniquePath[MAX_PATH]{};
    auto const tempDirectory = std::filesystem::temp_directory_path();
    auto const created = GetTempFileNameW(tempDirectory.c_str(), L"LHP", 0, uniquePath);
    LHOLO_CHECK(created != 0);
    if (!created) return;
    std::filesystem::path const path{uniquePath};
    lholo::app::ScopeExit cleanup([&]() noexcept {
        std::error_code error;
        std::filesystem::remove(path, error);
    });
    auto load = [&](std::string const& json, lholo::settings::Settings& settings) {
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << json;
            if (!file) throw std::runtime_error("Could not write owned settings fixture");
        }
        try { return lholo::settings::loadSettingsFile(path, settings); }
        catch (std::exception const&) { return false; }
    };
    lholo::settings::Settings hud;
    LHOLO_CHECK(load(R"({"version":13,"hudShowProjectedBlockName":false,"hudShowBlockEntity":"unused"})", hud));
    LHOLO_CHECK(!hud.hudShowProjectedBlockName);
    constexpr std::array currentKeys{
        "moveLeftHotkey", "moveRightHotkey", "moveForwardHotkey", "moveBackwardHotkey", "moveUpHotkey", "moveDownHotkey"
    };
    constexpr std::array legacyKeys{
        "moveXMinusHotkey", "moveXPlusHotkey", "moveZMinusHotkey", "moveZPlusHotkey", "moveYPlusHotkey", "moveYMinusHotkey"
    };
    for (std::size_t index = 0; index < currentKeys.size(); ++index) {
        for (bool modifiers : {false, true}) {
            auto const suffix = modifiers ? "Modifiers" : "";
            auto const value = modifiers ? 5 : 76;
            auto const fixture = std::string{"{\"version\":13,\""} + currentKeys[index] + suffix
                + "\":" + std::to_string(value) + ",\"" + legacyKeys[index] + suffix + "\":{}}";
            lholo::settings::Settings settings;
            LHOLO_CHECK(load(fixture, settings));
            LHOLO_CHECK((modifiers ? settings.moveHotkeyModifiers[index] : settings.moveHotkeys[index]) == value);
        }
    }
    // The selected current field still fails closed on a type error. A valid
    // legacy value cannot hide malformed current data or publish early fields.
    for (auto const* fixture : {
        R"({"version":13,"lastStructurePath":"changed","hudShowProjectedBlockName":{},"hudShowBlockEntity":false})",
        R"({"version":13,"lastStructurePath":"changed","moveLeftHotkey":{},"moveXMinusHotkey":76})",
        R"({"version":13,"lastStructurePath":"changed","moveLeftHotkeyModifiers":{},"moveXMinusHotkeyModifiers":5})"
    }) {
        lholo::settings::Settings settings;
        settings.lastStructurePath = "preserved";
        LHOLO_CHECK(!load(fixture, settings));
        LHOLO_CHECK(settings.lastStructurePath == "preserved");
    }
}

void testStructureSession() {
    using lholo::structure::LayerAxis;
    using lholo::structure::LayerDisplayMode;
    using lholo::structure::detail::SavedProjectionSnapshot;
    using lholo::structure::detail::StructureSession;

    auto& session = StructureSession::getInstance();
    session.clearLoaded(lholo::i18n::Message{lholo::i18n::TextKey::StatusNotLoaded});
    session.resetTransform();
    session.setLastPath("initial.mcstructure");
    session.setSavedProjection(SavedProjectionSnapshot{});

    auto snapshot = session.snapshot();
    LHOLO_CHECK(!snapshot.loaded);
    // The snapshot renders the stored message in the selected language.
    LHOLO_CHECK(snapshot.status == lholo::i18n::tr(lholo::i18n::TextKey::StatusNotLoaded));
    LHOLO_CHECK(snapshot.lastPath == "initial.mcstructure");
    LHOLO_CHECK(snapshot.transform.rotation == 0);
    LHOLO_CHECK(!snapshot.saved.available);

    auto loaded = std::make_shared<LoadedStructure>();
    loaded->sizeX = 7;
    loaded->sizeY = 5;
    loaded->sizeZ = 3;
    session.replaceLoaded(
        loaded,
        "active.mcstructure",
        lholo::i18n::Message{lholo::i18n::TextKey::StatusRestoredPending}
    );
    LHOLO_CHECK(session.setRotation(2));
    LHOLO_CHECK(!session.setRotation(2));
    LHOLO_CHECK(session.setMirror(1));
    LHOLO_CHECK(session.setOffsetX(12));
    LHOLO_CHECK(session.setOffsetY(-4));
    LHOLO_CHECK(session.setLayerDisplayMode(LayerDisplayMode::Single));
    LHOLO_CHECK(session.setDisplayLayer(4));
    LHOLO_CHECK(session.setLayerAxis(LayerAxis::X));

    snapshot = session.snapshot();
    LHOLO_CHECK(snapshot.loaded == loaded);
    LHOLO_CHECK(snapshot.maxLayerY == 4);
    LHOLO_CHECK(snapshot.maxLayerX == 6);
    LHOLO_CHECK(snapshot.transform.offsetX == 12);
    LHOLO_CHECK(snapshot.transform.offsetY == -4);

    // A coordinate layer is already a maximum index, not a count.
    session.setDisplayLayer(5);
    LHOLO_CHECK(session.adjustDisplayLayer(1));
    LHOLO_CHECK(session.transform().displayLayer == 6);
    session.setLayerAxis(LayerAxis::Y);
    session.setDisplayLayer(3);
    LHOLO_CHECK(session.adjustDisplayLayer(1));
    LHOLO_CHECK(session.transform().displayLayer == 4);
    LHOLO_CHECK(session.adjustDisplayLayer((std::numeric_limits<int>::max)()));
    LHOLO_CHECK(session.transform().displayLayer == 4);
    session.setLayerAxis(LayerAxis::X);
    session.setDisplayLayer(4);

    auto const activeGeneration=session.loaded()->generation;
    LHOLO_CHECK(!session.recordProjectionAnchor({},activeGeneration,90,91,92));
    LHOLO_CHECK(!session.recordProjectionAnchor(loaded,activeGeneration+1,90,91,92));
    LHOLO_CHECK(!session.savedProjection().available);
    LHOLO_CHECK(session.recordProjectionAnchor(loaded,activeGeneration,10,20,30));
    auto const saved = session.savedProjection();
    LHOLO_CHECK(saved.available);
    LHOLO_CHECK(saved.anchorX == 10);
    LHOLO_CHECK(saved.anchorY == 20);
    LHOLO_CHECK(saved.anchorZ == 30);
    LHOLO_CHECK(saved.transform.rotation == 2);
    LHOLO_CHECK(saved.transform.mirror == 1);
    LHOLO_CHECK(saved.structurePath == "active.mcstructure");

    auto layered = std::make_shared<LoadedStructure>();
    layered->sizeX = 3;
    layered->sizeY = 8;
    layered->sizeZ = 4;
    session.replaceLoaded(
        layered,
        "layered.mcstructure",
        lholo::i18n::Message{lholo::i18n::TextKey::StatusRestoredPending}
    );
    LHOLO_CHECK(!session.recordProjectionAnchor(loaded,activeGeneration,90,91,92));
    LHOLO_CHECK(session.savedProjection().anchorX==10);
    session.setLayerDisplayMode(LayerDisplayMode::UpToCurrent);
    session.setDisplayLayer(7);
    session.setLayerAxis(LayerAxis::Y);
    session.recordProjectionAnchor(40, 50, 60);
    session.clearLoaded(lholo::i18n::Message{lholo::i18n::TextKey::StatusProjectionClosed});
    session.setDisplayLayer(0); // Empty-menu clamping must not alter the saved layer.
    LHOLO_CHECK(!session.recordProjectionAnchor(layered,layered->generation,90,91,92));
    LHOLO_CHECK(session.savedProjection().anchorX==40);
    auto const layeredSaved = session.savedProjection();
    LHOLO_CHECK(layeredSaved.transform.layerDisplayMode == LayerDisplayMode::UpToCurrent);
    LHOLO_CHECK(layeredSaved.transform.displayLayer == 7);
    LHOLO_CHECK(layeredSaved.transform.layerAxis == LayerAxis::Y);

    session.setLayerDisplayMode(layeredSaved.transform.layerDisplayMode);
    session.setDisplayLayer(layeredSaved.transform.displayLayer);
    session.setLayerAxis(layeredSaved.transform.layerAxis);
    session.replaceLoaded(
        layered,
        layeredSaved.structurePath,
        lholo::i18n::Message{lholo::i18n::TextKey::StatusRestoredPending}
    );
    snapshot = session.snapshot();
    LHOLO_CHECK(snapshot.loaded == layered);
    LHOLO_CHECK(snapshot.maxLayerY == 7);
    LHOLO_CHECK(snapshot.transform.displayLayer == 7);

    session.clearLoaded(lholo::i18n::Message{lholo::i18n::TextKey::StatusProjectionClosed});
}

void testPlacementState() {
    using lholo::place::detail::FailedPlanKey;
    using lholo::place::detail::PlacementState;

    auto& state = PlacementState::getInstance();
    state.setEnabled(true);
    state.setRangeEnabled(true);
    state.setManualMode(true);
    state.setRadius(3);
    state.setAutoPlacementBreakCooldownSeconds(12);
    LHOLO_CHECK(state.beginManualPress(100, state.manualInputEpoch()));
    LHOLO_CHECK(!state.beginManualPress(120, state.manualInputEpoch()));
    state.setLastManualPlaceAt(80);
    state.setNextPlaceAt(140);
    state.setNextSwapAt(150);

    LHOLO_CHECK(state.enabled());
    LHOLO_CHECK(state.rangeEnabled());
    LHOLO_CHECK(state.manualMode());
    LHOLO_CHECK(state.radius() == 3);
    LHOLO_CHECK(state.autoPlacementBreakCooldownSeconds() == 12);
    LHOLO_CHECK(state.manualPressAt() == 100);
    LHOLO_CHECK(state.lastManualPlaceAt() == 80);
    LHOLO_CHECK(state.manualPlaceRequested());
    LHOLO_CHECK(state.manualHeld());
    LHOLO_CHECK(state.nextPlaceAt() == 140);
    LHOLO_CHECK(state.nextSwapAt() == 150);
    // Event continuation state is value-only and serial-scoped: a late or
    // superseded request cannot revive another exchange's receipt.
    auto const receipt = state.recordInventorySwap({19, 3, 1, 64, 2, 5, 100, 300});
    LHOLO_CHECK(receipt.serial != 0);
    auto const pending = state.pendingInventorySwap();
    LHOLO_CHECK(pending.has_value() && pending->serial == receipt.serial);
    lholo::place::detail::InventoryResumeTicket ticket{};
    ticket.serial = receipt.serial;
    ticket.ordinaryEasy = true;
    state.armInventoryResume(ticket);
    LHOLO_CHECK(state.inventoryResumeTicket().has_value());
    LHOLO_CHECK(!state.requestInventoryResume(receipt.serial + 1));
    LHOLO_CHECK(state.requestInventoryResume(receipt.serial));
    LHOLO_CHECK(!state.requestInventoryResume(receipt.serial));
    LHOLO_CHECK(state.takeInventoryResumeRequest() == receipt.serial);
    LHOLO_CHECK(state.takeInventoryResumeRequest() == 0);
    state.clearInventorySwap();
    LHOLO_CHECK(!state.pendingInventorySwap().has_value());
    LHOLO_CHECK(!state.inventoryResumeTicket().has_value());
    LHOLO_CHECK(state.nextSwapAt() == 0);
    state.setNextSwapAt(150);
    state.releaseManualPress();
    LHOLO_CHECK(!state.manualHeld());
    LHOLO_CHECK(state.manualPlaceRequested());
    state.cancelManualPress();
    LHOLO_CHECK(!state.manualPlaceRequested());

    constexpr std::int64_t recentCell = 0x123456789LL;
    state.recordRecentPlacement(recentCell, 100, 150);
    LHOLO_CHECK(state.recentPlacementActive(recentCell, 149));
    LHOLO_CHECK(!state.recentPlacementActive(recentCell, 150));
    state.recordRecentPlacement(recentCell, 1000, 1500);
    state.recordLocalPlacement(recentCell,1000,20);
    LHOLO_CHECK(state.recentPlacementActive(recentCell,1001));
    state.observePlacementTick(21);
    LHOLO_CHECK(!state.recentPlacementActive(recentCell,1050));
    LHOLO_CHECK(state.handleProjectionBreak(recentCell,1040,1050,false,10));
    LHOLO_CHECK(!state.autoPlacementSuppressed(recentCell,1050));
    LHOLO_CHECK(!state.handleProjectionBreak(recentCell+1,1040,1050,true,10));
    LHOLO_CHECK(state.autoPlacementSuppressed(recentCell+1,11039));
    LHOLO_CHECK(!state.autoPlacementSuppressed(recentCell+1,11040));
    LHOLO_CHECK(!state.autoPlacementSuppressionsActive(11040));
    LHOLO_CHECK(!state.recentPlacementActive(recentCell,1050));
    state.recordRecentPlacement(recentCell,1050,1550);
    state.recordLocalPlacement(recentCell,1050,21);
    state.observePlacementTick(22);
    LHOLO_CHECK(state.consumeLocalPlacementRollback(recentCell,1090,1100));
    LHOLO_CHECK(state.recentPlacementActive(recentCell,1249));
    LHOLO_CHECK(!state.recentPlacementActive(recentCell,1250));
    LHOLO_CHECK(!state.consumeLocalPlacementRollback(recentCell,1090,1250));
    state.recordLocalPlacement(recentCell,1100,22);
    state.observePlacementTick(23);
    LHOLO_CHECK(state.consumeLocalPlacementRollback(recentCell,1150,1160));
    LHOLO_CHECK(state.recentPlacementActive(recentCell,1659));
    LHOLO_CHECK(!state.recentPlacementActive(recentCell,1660));

    // The 0/150/500 ms escalation is per cell. Independent cells must each
    // build their own history rather than inheriting another cell's failures.
    for(int failureCount=1;failureCount<=3;++failureCount) {
        auto const cell=recentCell+0x1000+failureCount;
        std::uint64_t at=3000;
        for(int index=0;index<failureCount;++index) {
            auto const tick=40+index*2;
            state.recordLocalPlacement(cell,at,static_cast<std::uint64_t>(tick));
            state.observePlacementTick(static_cast<std::uint64_t>(tick+1));
            LHOLO_CHECK(state.consumeLocalPlacementRollback(cell,at+10,at+20));
            at+=100;
        }
        auto const now=at-80; // Timestamp of the final consume call above.
        auto const delay=failureCount==1?0u:failureCount==2?150u:500u;
        if(delay==0) {
            LHOLO_CHECK(!state.recentPlacementActive(cell,now));
        } else {
            LHOLO_CHECK(state.recentPlacementActive(cell,now+delay-1));
            LHOLO_CHECK(!state.recentPlacementActive(cell,now+delay));
        }
    }

    constexpr std::int64_t suppressedCell = 0x23456789ALL;
    LHOLO_CHECK(!state.autoPlacementSuppressionsActive(100));
    state.suppressAutoPlacement(suppressedCell, 200);
    LHOLO_CHECK(state.autoPlacementSuppressionsActive(100));
    LHOLO_CHECK(state.autoPlacementSuppressed(suppressedCell, 199));
    LHOLO_CHECK(!state.autoPlacementSuppressionsActive(200));
    LHOLO_CHECK(!state.autoPlacementSuppressed(suppressedCell, 200));

    // Extending the current earliest entry may leave the cheap expiry hint at
    // its old value, but the first boundary refresh must retain the live entry.
    state.suppressAutoPlacement(suppressedCell, 300);
    state.suppressAutoPlacement(suppressedCell, 350);
    LHOLO_CHECK(state.autoPlacementSuppressionsActive(300));
    LHOLO_CHECK(state.autoPlacementSuppressed(suppressedCell, 349));
    LHOLO_CHECK(!state.autoPlacementSuppressionsActive(350));

    FailedPlanKey const failedKey{recentCell, 42, 7, 1, 2, 3, 4, 5, 6};
    state.cacheFailedPlan(failedKey, 200, 250);
    LHOLO_CHECK(state.failedPlanCached(failedKey, 249));
    LHOLO_CHECK(!state.failedPlanCached(failedKey, 250));

    state.setAimedProjectedBlockName("Test projected block");
    LHOLO_CHECK(state.aimedProjectedBlockName() == "Test projected block");

    state.recordRecentPlacement(recentCell, 400, 500);
    state.suppressAutoPlacement(suppressedCell, 500);
    state.cacheFailedPlan(failedKey, 400, 500);
    state.resetDimensionSession();
    LHOLO_CHECK(state.enabled());
    LHOLO_CHECK(state.rangeEnabled());
    LHOLO_CHECK(state.manualMode());
    LHOLO_CHECK(!state.manualHeld());
    LHOLO_CHECK(!state.manualPlaceRequested());
    LHOLO_CHECK(state.manualPressAt() == 0);
    LHOLO_CHECK(state.lastManualPlaceAt() == 0);
    LHOLO_CHECK(state.nextPlaceAt() == 0);
    LHOLO_CHECK(state.nextSwapAt() == 0);
    LHOLO_CHECK(!state.recentPlacementActive(recentCell, 400));
    LHOLO_CHECK(!state.autoPlacementSuppressionsActive(400));
    LHOLO_CHECK(!state.autoPlacementSuppressed(suppressedCell, 400));
    LHOLO_CHECK(!state.failedPlanCached(failedKey, 400));
    LHOLO_CHECK(state.aimedProjectedBlockName().empty());
    LHOLO_CHECK(state.radius() == 3);
    LHOLO_CHECK(state.autoPlacementBreakCooldownSeconds() == 12);

    LHOLO_CHECK(state.beginManualPress(450, state.manualInputEpoch()));
    state.setAimedProjectedBlockName("World projected block");
    state.suppressAutoPlacement(suppressedCell, 500);
    state.resetWorldSession();
    LHOLO_CHECK(!state.enabled());
    LHOLO_CHECK(!state.rangeEnabled());
    LHOLO_CHECK(!state.manualMode());
    LHOLO_CHECK(!state.manualHeld());
    LHOLO_CHECK(!state.manualPlaceRequested());
    LHOLO_CHECK(state.manualPressAt() == 0);
    LHOLO_CHECK(state.lastManualPlaceAt() == 0);
    LHOLO_CHECK(state.nextPlaceAt() == 0);
    LHOLO_CHECK(state.nextSwapAt() == 0);
    LHOLO_CHECK(!state.recentPlacementActive(recentCell, 0));
    LHOLO_CHECK(!state.autoPlacementSuppressionsActive(0));
    LHOLO_CHECK(!state.autoPlacementSuppressed(suppressedCell, 0));
    LHOLO_CHECK(!state.failedPlanCached(failedKey, 0));
    LHOLO_CHECK(state.aimedProjectedBlockName().empty());
    // User configuration survives a world transition.
    LHOLO_CHECK(state.radius() == 3);
    LHOLO_CHECK(state.autoPlacementBreakCooldownSeconds() == 12);

    // Exclusive mode selection is the persisted preference. A malformed
    // snapshot with two flags must still leave exactly one route armed, and a
    // world transition must restore the desired route after clearing queues.
    (void)state.setPlacementMode(lholo::place::PlacementMode::Off);
    LHOLO_CHECK(!state.setPlacementMode(lholo::place::PlacementMode::Off));
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Off);
    LHOLO_CHECK(state.setPlacementMode(lholo::place::PlacementMode::Easy));
    LHOLO_CHECK(state.enabled() && !state.rangeEnabled() && !state.manualMode());
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(state.setPlacementMode(lholo::place::PlacementMode::Range));
    LHOLO_CHECK(!state.enabled() && state.rangeEnabled() && !state.manualMode());
    LHOLO_CHECK(state.setPlacementMode(lholo::place::PlacementMode::Manual));
    LHOLO_CHECK(!state.enabled() && !state.rangeEnabled() && state.manualMode());
    LHOLO_CHECK(state.setPlacementMode(lholo::place::PlacementMode::Easy));

    // The high-speed route is a separate explicit mode. Enabling ordinary Easy
    // (or loading legacy burst values) must never set it, and its own key is a
    // variant toggle that returns to ordinary Easy rather than Off.
    LHOLO_CHECK(!state.easyMultiMode());
    LHOLO_CHECK(state.setPlacementMode(lholo::place::PlacementMode::EasyMulti));
    LHOLO_CHECK(state.enabled() && state.easyMultiMode()
        && !state.rangeEnabled() && !state.manualMode());
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::EasyMulti);
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::EasyMulti);
    auto multiToggle = state.toggleMode(lholo::place::PlacementMode::EasyMulti);
    LHOLO_CHECK(multiToggle && *multiToggle == lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(state.enabled() && !state.easyMultiMode());
    multiToggle = state.toggleMode(lholo::place::PlacementMode::EasyMulti);
    LHOLO_CHECK(multiToggle && *multiToggle == lholo::place::PlacementMode::EasyMulti);
    LHOLO_CHECK(state.easyMultiMode());
    LHOLO_CHECK(state.setPlacementMode(lholo::place::PlacementMode::Easy));

    // The keyboard path uses toggleMode(): one target key replaces any other
    // route and pressing the active route again turns it off. Every transition
    // must stay exclusive and update the persisted desired mode.
    auto toggled = state.toggleMode(lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(toggled && *toggled == lholo::place::PlacementMode::Off);
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Off);
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Off);
    toggled = state.toggleMode(lholo::place::PlacementMode::Range);
    LHOLO_CHECK(toggled && *toggled == lholo::place::PlacementMode::Range);
    LHOLO_CHECK(!state.enabled() && state.rangeEnabled() && !state.manualMode());
    toggled = state.toggleMode(lholo::place::PlacementMode::Manual);
    LHOLO_CHECK(toggled && *toggled == lholo::place::PlacementMode::Manual);
    LHOLO_CHECK(!state.enabled() && !state.rangeEnabled() && state.manualMode());
    toggled = state.toggleMode(lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(toggled && *toggled == lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(state.enabled() && !state.rangeEnabled() && !state.manualMode());
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Easy);
    toggled = state.toggleMode(lholo::place::PlacementMode::Manual);
    LHOLO_CHECK(toggled && *toggled == lholo::place::PlacementMode::Manual);
    LHOLO_CHECK(!state.toggleMode(lholo::place::PlacementMode::Off));
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Manual);

    // A menu frame that was built before the key press must not resurrect the
    // old mode or overwrite the new desired mode.
    auto const staleMenuFrame = state.modes();
    toggled = state.toggleMode(lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(toggled && *toggled == lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(!state.applyModes(staleMenuFrame));
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Easy);

    // A multi-flag menu snapshot resolves to the executor's manual > easy >
    // range priority and updates the desired mode too.
    auto snapshotModes = state.modes();
    snapshotModes.enabled = false;
    snapshotModes.range = true;
    snapshotModes.manual = true;
    LHOLO_CHECK(state.applyModes(snapshotModes));
    LHOLO_CHECK(!state.enabled() && !state.rangeEnabled() && state.manualMode());
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Manual);
    snapshotModes = state.modes();
    snapshotModes.enabled = true;
    snapshotModes.range = true;
    snapshotModes.manual = false;
    LHOLO_CHECK(state.applyModes(snapshotModes));
    LHOLO_CHECK(state.enabled() && !state.rangeEnabled() && !state.manualMode());
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Easy);
    // A malformed snapshot carrying both Easy and EasyMulti resolves to the
    // explicit high-speed variant, never to an accidental ordinary route.
    snapshotModes = state.modes();
    snapshotModes.enabled = true;
    snapshotModes.multi = true;
    snapshotModes.range = true;
    snapshotModes.manual = false;
    LHOLO_CHECK(state.applyModes(snapshotModes));
    LHOLO_CHECK(state.easyMultiMode() && !state.rangeEnabled() && !state.manualMode());
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::EasyMulti);

    // World transitions clear EasyMulti runtime state too and restore it only
    // from the separately persisted desired mode.
    state.resetWorldSession();
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Off);
    LHOLO_CHECK(!state.easyMultiMode());
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::EasyMulti);
    LHOLO_CHECK(state.restoreDesiredMode());
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::EasyMulti);
    LHOLO_CHECK(state.setPlacementMode(lholo::place::PlacementMode::Easy));

    state.suppressAutoPlacement(suppressedCell, 900);
    state.cacheFailedPlan(failedKey, 500, 900);
    state.resetWorldSession();
    // The transition itself leaves every route off and every queue empty...
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Off);
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(!state.manualHeld());
    LHOLO_CHECK(!state.autoPlacementSuppressionsActive(500));
    LHOLO_CHECK(!state.failedPlanCached(failedKey, 500));
    LHOLO_CHECK(state.radius() == 3);
    // ...and the world-exit owner then restores the persisted preference.
    LHOLO_CHECK(state.restoreDesiredMode());
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(!state.restoreDesiredMode());

    LHOLO_CHECK(state.setPlacementMode(lholo::place::PlacementMode::Off));
    state.resetWorldSession();
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Off);
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Off);

    // A stale all-off menu model must not erase a desired mode that is waiting
    // to be restored (disable -> enable leaves runtime off, desired retained).
    state.setPlacementMode(lholo::place::PlacementMode::Manual);
    state.resetWorldSession();
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Off);
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Manual);
    LHOLO_CHECK(state.applyModes(state.modes()));
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Off);
    LHOLO_CHECK(state.desiredMode() == lholo::place::PlacementMode::Manual);
    LHOLO_CHECK(state.restoreDesiredMode());
    LHOLO_CHECK(state.placementMode() == lholo::place::PlacementMode::Manual);
    LHOLO_CHECK(state.setPlacementMode(lholo::place::PlacementMode::Off));
    state.resetWorldSession();

    // Hook availability controls only the effective route. Hotkeys still
    // update and cancel the remembered intent while that route is stopped.
    (void)state.setPlacementMode(lholo::place::PlacementMode::Easy,false);
    LHOLO_CHECK(state.desiredMode()==lholo::place::PlacementMode::Easy);
    LHOLO_CHECK(state.placementMode()==lholo::place::PlacementMode::Off);
    toggled=state.toggleMode(lholo::place::PlacementMode::Range,false);
    LHOLO_CHECK(toggled && *toggled==lholo::place::PlacementMode::Range);
    LHOLO_CHECK(state.desiredMode()==lholo::place::PlacementMode::Range);
    LHOLO_CHECK(state.placementMode()==lholo::place::PlacementMode::Off);
    toggled=state.toggleMode(lholo::place::PlacementMode::Range,false);
    LHOLO_CHECK(toggled && *toggled==lholo::place::PlacementMode::Off);
    LHOLO_CHECK(state.desiredMode()==lholo::place::PlacementMode::Off);
    LHOLO_CHECK(state.restoreDesiredMode(false)==false);
    LHOLO_CHECK(state.placementMode()==lholo::place::PlacementMode::Off);

    state.setRadius(4);
    state.setAutoPlacementBreakCooldownSeconds(10);
}

void testStructureUiState() {
    using lholo::structure::detail::HudStateSnapshot;
    using lholo::structure::detail::StructureUiState;

    {
        std::array const fields{&HudStateSnapshot::showFileName, &HudStateSnapshot::showLayer,
            &HudStateSnapshot::showOverallProgress, &HudStateSnapshot::showProgress,
            &HudStateSnapshot::showWrongState, &HudStateSnapshot::showWrongType,
            &HudStateSnapshot::showExtraBlocks, &HudStateSnapshot::showProjectedBlockName};
        HudStateSnapshot hud;
        for (auto field : fields) hud.*field = false;
        LHOLO_CHECK(!hud.hasVisibleFields());
        for (auto field : fields) {
            hud.*field = true;
            LHOLO_CHECK(hud.hasVisibleFields());
            hud.enabled = false;
            LHOLO_CHECK(!hud.hasVisibleFields());
            hud.enabled = true;
            hud.*field = false;
        }
    }

    auto& state = StructureUiState::getInstance();
    state.resetHotkeys();
    state.resetHotkeyState();
    state.stopHotkeyCapture();
    (void)state.consumePendingHotkeyActions();
    state.clearMaterials();
    LHOLO_CHECK(state.projectionOffsetWheelEnabled());
    LHOLO_CHECK(state.projectionOffsetModifiers() == lholo::ui::kHotkeyModifierAlt);
    LHOLO_CHECK(state.setProjectionOffsetWheelEnabled(false));
    LHOLO_CHECK(!state.setProjectionOffsetWheelEnabled(false));
    LHOLO_CHECK(state.setProjectionOffsetWheelEnabled(true));
    LHOLO_CHECK(state.projectionOffsetWheelEnabled());
    // Ctrl-only/Shift-only masks would steal sprint/sneak wheel scrolling, so
    // they normalize to the mandatory Alt default instead of being armed.
    LHOLO_CHECK(!state.setProjectionOffsetModifiers(lholo::ui::kHotkeyModifierControl));
    LHOLO_CHECK(!state.setProjectionOffsetModifiers(lholo::ui::kHotkeyModifierShift));
    LHOLO_CHECK(state.setProjectionOffsetModifiers(0));
    LHOLO_CHECK(state.projectionOffsetModifiers() == 0);
    LHOLO_CHECK(!state.projectionOffsetModifiersHeld());
    state.setAltHeld(true);
    LHOLO_CHECK(!state.projectionOffsetModifiersHeld());
    state.setAltHeld(false);
    LHOLO_CHECK(state.setProjectionOffsetModifiers(
        lholo::ui::kHotkeyModifierAlt | lholo::ui::kHotkeyModifierShift));
    LHOLO_CHECK(state.projectionOffsetModifiers()
        == (lholo::ui::kHotkeyModifierAlt | lholo::ui::kHotkeyModifierShift));
    state.setAltHeld(true);
    LHOLO_CHECK(!state.projectionOffsetModifiersHeld());
    state.setShiftHeld(true);
    LHOLO_CHECK(state.projectionOffsetModifiersHeld());
    state.setControlHeld(true);
    LHOLO_CHECK(!state.projectionOffsetModifiersHeld());
    state.setControlHeld(false);
    LHOLO_CHECK(state.projectionOffsetModifiersHeld());
    state.setShiftHeld(false);
    LHOLO_CHECK(!state.projectionOffsetModifiersHeld());
    LHOLO_CHECK(state.setProjectionOffsetWheelEnabled(false));
    LHOLO_CHECK(!state.projectionOffsetModifiersHeld());
    LHOLO_CHECK(state.setProjectionOffsetWheelEnabled(true));
    LHOLO_CHECK(state.setProjectionOffsetModifiers(lholo::ui::kHotkeyModifierAlt));
    state.setAltHeld(false);

    auto hud = state.hud();
    hud.enabled = false;
    hud.showLayer = false;
    hud.showProjectedBlockName = false;
    hud.position = 3;
    hud.uiScale = 1.5f;
    LHOLO_CHECK(state.applyHud(hud));
    LHOLO_CHECK(!state.applyHud(hud));
    auto const appliedHud = state.hud();
    LHOLO_CHECK(!appliedHud.enabled);
    LHOLO_CHECK(!appliedHud.showLayer);
    LHOLO_CHECK(!appliedHud.showProjectedBlockName);
    LHOLO_CHECK(appliedHud.position == 3);
    LHOLO_CHECK(appliedHud.uiScale == 1.5f);

    state.resetHotkeys();
    auto const guiSlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::Gui);
    auto const moveLeftSlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::MoveLeft);
    auto const moveRightSlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::MoveRight);
    auto const layerIncreaseSlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::LayerIncrease);
    auto const loadProjectionSlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::LoadProjection);
    auto const closeProjectionSlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::CloseProjection);
    auto const toggleManualSlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::ToggleManualPlacement);
    auto const toggleEasySlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::ToggleEasyPlace);
    auto const toggleRangeSlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::ToggleRangePlace);
    auto const toggleMultiSlot = lholo::input::hotkeyIndex(lholo::input::HotkeyId::ToggleEasyPlaceMulti);
    LHOLO_CHECK(state.hotkey(guiSlot).key == VK_INSERT);
    LHOLO_CHECK(state.hotkey(guiSlot).modifiers == 0);
    LHOLO_CHECK(state.hotkey(moveLeftSlot).key == VK_LEFT);
    LHOLO_CHECK(state.hotkey(layerIncreaseSlot).key == VK_UP);
    LHOLO_CHECK(state.hotkey(loadProjectionSlot).key == 0);
    LHOLO_CHECK(state.hotkey(closeProjectionSlot).key == 0);
    LHOLO_CHECK(state.hotkey(toggleManualSlot).key == 0);
    LHOLO_CHECK(state.hotkey(toggleEasySlot).key == 0);
    LHOLO_CHECK(state.hotkey(toggleRangeSlot).key == 0);
    LHOLO_CHECK(state.hotkey(toggleMultiSlot).key == 0);
    LHOLO_CHECK(toggleManualSlot < toggleEasySlot && toggleEasySlot < toggleRangeSlot
        && toggleRangeSlot < toggleMultiSlot);

    // Every persistent slot has an explicit default; a shifted table would
    // silently bind one action to another slot.
    struct ExpectedDefault { std::size_t slot; unsigned key; unsigned modifiers; };
    std::array<ExpectedDefault, lholo::input::kHotkeyCount> const expectedDefaults{{
        {guiSlot, VK_INSERT, 0},
        {moveLeftSlot, VK_LEFT, lholo::ui::kHotkeyModifierControl},
        {moveRightSlot, VK_RIGHT, lholo::ui::kHotkeyModifierControl},
        {lholo::input::hotkeyIndex(lholo::input::HotkeyId::MoveForward), VK_UP, lholo::ui::kHotkeyModifierControl},
        {lholo::input::hotkeyIndex(lholo::input::HotkeyId::MoveBackward), VK_DOWN, lholo::ui::kHotkeyModifierControl},
        {lholo::input::hotkeyIndex(lholo::input::HotkeyId::MoveUp), VK_UP, lholo::ui::kHotkeyModifierShift},
        {lholo::input::hotkeyIndex(lholo::input::HotkeyId::MoveDown), VK_DOWN, lholo::ui::kHotkeyModifierShift},
        {layerIncreaseSlot, VK_UP, lholo::ui::kHotkeyModifierAlt},
        {lholo::input::hotkeyIndex(lholo::input::HotkeyId::LayerDecrease), VK_DOWN, lholo::ui::kHotkeyModifierAlt},
        {loadProjectionSlot, 0, 0},
        {closeProjectionSlot, 0, 0},
        {toggleManualSlot, 0, 0},
        {lholo::input::hotkeyIndex(lholo::input::HotkeyId::OpenPlaced), 0, 0},
        {lholo::input::hotkeyIndex(lholo::input::HotkeyId::OpenFiles), 0, 0},
        {lholo::input::hotkeyIndex(lholo::input::HotkeyId::OpenVerification), 0, 0},
        {lholo::input::hotkeyIndex(lholo::input::HotkeyId::OpenMaterials), 0, 0},
        {toggleEasySlot, 0, 0},
        {toggleRangeSlot, 0, 0},
        {toggleMultiSlot, 0, 0}
    }};
    for (auto const& expected : expectedDefaults) {
        LHOLO_CHECK(expected.slot < lholo::input::kHotkeyCount);
        LHOLO_CHECK(state.hotkey(expected.slot).key == expected.key);
        LHOLO_CHECK(state.hotkey(expected.slot).modifiers == expected.modifiers);
    }

    state.beginHotkeyCapture(moveLeftSlot);
    LHOLO_CHECK(state.capturingHotkey() == moveLeftSlot);
    state.setHotkey(moveRightSlot, 'K', lholo::ui::kHotkeyModifierControl);
    state.bindCapturedHotkey(moveLeftSlot, 'K', lholo::ui::kHotkeyModifierControl);
    LHOLO_CHECK(state.hotkey(moveLeftSlot).key == 'K');
    LHOLO_CHECK(state.hotkey(moveRightSlot).key == 0);
    LHOLO_CHECK(!state.capturingHotkey());

    // Closing the menu or losing focus must cancel a pending rebind instead of
    // swallowing the next in-game keystroke.
    state.setGuiVisible(true);
    state.beginHotkeyCapture(moveLeftSlot);
    LHOLO_CHECK(state.capturingHotkey() == moveLeftSlot);
    state.setGuiVisible(false);
    LHOLO_CHECK(!state.capturingHotkey());
    state.beginHotkeyCapture(moveLeftSlot);
    state.resetHotkeyState(); // WM_KILLFOCUS path
    LHOLO_CHECK(!state.capturingHotkey());

    // Ordinary (non-direct-route) duplicates are reported too, so the page can
    // warn that the later handler is unreachable.
    state.setHotkey(moveLeftSlot, 'J', 0);
    state.setHotkey(moveRightSlot, 'J', 0);
    LHOLO_CHECK(state.firstHotkeyConflict(moveLeftSlot) == moveRightSlot);
    LHOLO_CHECK(state.firstHotkeyConflict(moveRightSlot) == moveLeftSlot);
    state.clearHotkey(moveLeftSlot);
    state.clearHotkey(moveRightSlot);

    state.setControlHeld(true);
    state.setShiftHeld(true);
    LHOLO_CHECK(
        state.currentHotkeyModifiers()
        == (lholo::ui::kHotkeyModifierControl | lholo::ui::kHotkeyModifierShift)
    );
    state.setControlHeld(false);
    state.setShiftHeld(false);

    state.resetHotkeys();
    LHOLO_CHECK(state.tryPressHotkey(guiSlot));
    LHOLO_CHECK(!state.tryPressHotkey(guiSlot));
    LHOLO_CHECK(state.releaseHotkeysForKey(VK_INSERT, 100));
    LHOLO_CHECK(state.releaseHotkeysForKey(VK_INSERT, 150));
    LHOLO_CHECK(!state.releaseHotkeysForKey(VK_INSERT, 201));

    // The state only accumulates a delta now; which world direction a move
    // hotkey produces is resolved in ViewMoveBasis from the player's facing.
    state.queueOffsetDelta(-1, 1, 0);
    state.queueLayerDelta(-1);
    state.queueLoadProjection();
    state.queueCloseProjection();
    state.queueToggleManualPlacement();
    state.queueToggleEasyPlace();
    state.queueToggleRangePlace();
    state.requestSettingsSave();
    auto const pending = state.consumePendingHotkeyActions();
    LHOLO_CHECK(pending.offsetX == -1);
    LHOLO_CHECK(pending.offsetY == 1);
    LHOLO_CHECK(pending.offsetZ == 0);
    LHOLO_CHECK(pending.layerDelta == -1);
    LHOLO_CHECK(pending.loadProjection);
    LHOLO_CHECK(pending.closeProjection);
    LHOLO_CHECK(pending.toggleManualPlacement);
    LHOLO_CHECK(pending.toggleEasyPlace);
    LHOLO_CHECK(pending.toggleRangePlace);
    LHOLO_CHECK(pending.settingsSave);

    state.clearMaterials();
    LHOLO_CHECK(!state.materialListReady());
    state.requestMaterialList();
    LHOLO_CHECK(state.consumeMaterialListRequest());
    LHOLO_CHECK(!state.consumeMaterialListRequest());
    state.replaceMaterialRequirements({
        {.displayName = "Stone", .typeName = "minecraft:stone",
         .itemId = "minecraft:stone", .count = 12}
    });
    LHOLO_CHECK(state.materialListReady());
    // Reopening a completed list must not queue another full structure scan.
    state.requestMaterialList();
    LHOLO_CHECK(!state.consumeMaterialListRequest());
    auto const materials = state.materialRequirements();
    LHOLO_CHECK(materials.size() == 1);
    LHOLO_CHECK(materials[0].typeName == "minecraft:stone");
    LHOLO_CHECK(materials[0].itemId == "minecraft:stone");
    LHOLO_CHECK(materials[0].count == 12);

    auto hudMaterials = state.materialHudSnapshot();
    LHOLO_CHECK(!hudMaterials.ready);
    state.replaceMaterialHudSnapshot(
        {{.displayName = "Glass", .typeName = "minecraft:glass",
          .itemId = "minecraft:glass", .count = 5}},
        {2}
    );
    hudMaterials = state.materialHudSnapshot();
    LHOLO_CHECK(hudMaterials.ready);
    LHOLO_CHECK(hudMaterials.requirements.size() == 1);
    LHOLO_CHECK(hudMaterials.requirements[0].count == 5);
    LHOLO_CHECK(hudMaterials.available.size() == 1);
    LHOLO_CHECK(hudMaterials.available[0] == 2);
    // Updating the current-layer HUD must not replace the whole-structure list.
    LHOLO_CHECK(state.materialRequirements()[0].typeName == "minecraft:stone");
    state.clearMaterialHud();
    LHOLO_CHECK(!state.materialHudSnapshot().ready);

    state.setExperimentalConsentGiven(true);
    state.setMaterialHudEnabled(true);
    state.setMaterialHudPosition(3);
    state.setActionHint(lholo::i18n::Message{lholo::i18n::TextKey::StatusWorldExited}, 1234);
    LHOLO_CHECK(state.experimentalConsentGiven());
    LHOLO_CHECK(state.materialHudEnabled());
    LHOLO_CHECK(state.materialHudPosition() == 3);
    auto const hint = state.actionHint();
    LHOLO_CHECK(hint.text == lholo::i18n::tr(lholo::i18n::TextKey::StatusWorldExited));
    LHOLO_CHECK(hint.expiry == 1234);

    state.setGuiVisible(false);
    LHOLO_CHECK(state.toggleGuiVisible());
    LHOLO_CHECK(state.guiVisible());
    state.setOpeningInputBlockFrames(1);
    LHOLO_CHECK(state.openingInputBlocked());
    state.consumeOpeningInputBlockFrame();
    LHOLO_CHECK(!state.openingInputBlocked());

    state.setGuiVisible(true);
    state.setOpeningInputBlockFrames(3);
    state.setBlockGameInputUntil(900);
    state.beginHotkeyCapture(moveLeftSlot);
    state.setControlHeld(true);
    state.queueOffsetDelta(1, 0, 0);
    state.queueLayerDelta(1);
    state.queueLoadProjection();
    state.queueCloseProjection();
    state.requestSettingsSave();
    state.setProjectionOffsetWheelEnabled(false);
    state.setProjectionOffsetModifiers(
        lholo::ui::kHotkeyModifierAlt | lholo::ui::kHotkeyModifierShift);
    state.replaceMaterialRequirements({
        {.displayName = "Stone", .typeName = "minecraft:stone",
         .itemId = "minecraft:stone", .count = 4}
    });
    state.replaceMaterialHudSnapshot(
        {{.displayName = "Glass", .typeName = "minecraft:glass",
          .itemId = "minecraft:glass", .count = 2}},
        {1}
    );
    state.setActionHint(lholo::i18n::Message{lholo::i18n::TextKey::StatusWorldExited}, 9999);
    state.resetWorldSession();
    LHOLO_CHECK(!state.guiVisible());
    LHOLO_CHECK(!state.openingInputBlocked());
    LHOLO_CHECK(state.blockGameInputUntil() == 0);
    LHOLO_CHECK(!state.capturingHotkey());
    LHOLO_CHECK(state.currentHotkeyModifiers() == 0);
    LHOLO_CHECK(!state.materialListReady());
    LHOLO_CHECK(!state.materialHudSnapshot().ready);
    LHOLO_CHECK(state.actionHint().text.empty());
    LHOLO_CHECK(state.actionHint().expiry == 0);
    auto const afterWorldExit = state.consumePendingHotkeyActions();
    LHOLO_CHECK(afterWorldExit.offsetX == 0);
    LHOLO_CHECK(afterWorldExit.offsetY == 0);
    LHOLO_CHECK(afterWorldExit.offsetZ == 0);
    LHOLO_CHECK(afterWorldExit.layerDelta == 0);
    LHOLO_CHECK(!afterWorldExit.loadProjection);
    LHOLO_CHECK(!afterWorldExit.closeProjection);
    LHOLO_CHECK(!afterWorldExit.toggleManualPlacement);
    LHOLO_CHECK(!afterWorldExit.toggleEasyPlace);
    LHOLO_CHECK(!afterWorldExit.toggleRangePlace);
    // A pending settings write is not world-owned and must still complete.
    LHOLO_CHECK(afterWorldExit.settingsSave);
    LHOLO_CHECK(state.experimentalConsentGiven());
    LHOLO_CHECK(state.materialHudEnabled());
    LHOLO_CHECK(state.materialHudPosition() == 3);
    // The wheel gesture switch and its modifier chord are user preferences, so
    // leaving a world keeps them whereas the transient flags above are cleared.
    LHOLO_CHECK(!state.projectionOffsetWheelEnabled());
    LHOLO_CHECK(state.projectionOffsetModifiers()
        == (lholo::ui::kHotkeyModifierAlt | lholo::ui::kHotkeyModifierShift));

    state.setGuiVisible(false);
    state.resetHotkeys();
    // "Reset all hotkeys" also restores the wheel gesture and Alt default.
    LHOLO_CHECK(state.projectionOffsetWheelEnabled());
    LHOLO_CHECK(state.projectionOffsetModifiers() == lholo::ui::kHotkeyModifierAlt);
    state.resetHotkeyState();
    state.clearMaterials();
    LHOLO_CHECK(!state.materialListReady());
    state.setExperimentalConsentGiven(false);
    state.setMaterialHudEnabled(false);
    state.setMaterialHudPosition(3);
    state.setActionHint({}, 0);
    state.applyHud(HudStateSnapshot{});
}

void testMaterialAndVerifierHudConsistency() {
    using namespace lholo::structure;
    // A real block of the expected type still supplies material even if its
    // facing/open/powered state is different. Verification is independently
    // responsible for warning about that wrong state.
    constexpr auto bodyPresent = materialTypePresentMask(true,true,true,false,false);
    LHOLO_CHECK(bodyPresent == MaterialBodyPresent);
    LHOLO_CHECK(!materialStillNeeded(bodyPresent,false));
    LHOLO_CHECK(materialStillNeeded(bodyPresent,true));
    LHOLO_CHECK(materialTypePresentMask(true,true,false,false,false) == 0);
    LHOLO_CHECK(materialStillNeeded(0,false));
    LHOLO_CHECK(materialTypePresentMask(false,true,true,true,true) == 0);
    constexpr auto waterlogged = materialTypePresentMask(true,true,true,true,false);
    LHOLO_CHECK(waterlogged == MaterialBodyPresent);
    LHOLO_CHECK(!materialStillNeeded(waterlogged,false)
        && materialStillNeeded(waterlogged,true));
    constexpr auto liquidOnly = materialTypePresentMask(true,true,false,true,true);
    LHOLO_CHECK(liquidOnly == MaterialLiquidPresent);
    LHOLO_CHECK(materialStillNeeded(liquidOnly,false)
        && !materialStillNeeded(liquidOnly,true));
    constexpr auto complete = materialTypePresentMask(true,true,true,true,true);
    LHOLO_CHECK(complete == (MaterialBodyPresent|MaterialLiquidPresent));
    LHOLO_CHECK(!materialStillNeeded(complete,false)
        && !materialStillNeeded(complete,true));
    LHOLO_CHECK(materialNeededDelta(0, MaterialBodyPresent, false) == -1);
    LHOLO_CHECK(materialNeededDelta(MaterialBodyPresent, 0, false) == 1);
    LHOLO_CHECK(materialNeededDelta(0, MaterialLiquidPresent, false) == 0);
    LHOLO_CHECK(materialNeededDelta(0, MaterialLiquidPresent, true) == -1);
    LHOLO_CHECK(materialNeededDelta(MaterialBodyPresent, complete, false) == 0);
    LHOLO_CHECK(materialNeededDelta(MaterialBodyPresent, complete, true) == -1);
    LHOLO_CHECK(materialNeededDelta(complete, MaterialBodyPresent, true) == 1);
    LHOLO_CHECK(materialNeededDelta(complete, complete, true) == 0);
    std::vector<lholo::projection::MaterialProgressChange> history{
        {2, 0, 0, MaterialBodyPresent},
        {4, 0, MaterialBodyPresent, 0},
        {6, 0, 0, MaterialLiquidPresent}
    };
    auto changes = lholo::projection::materialChangesSince(history, 1, 2, 6);
    LHOLO_CHECK(changes && changes->size() == 2
        && (*changes)[0].revision == 4 && (*changes)[1].revision == 6);
    changes = lholo::projection::materialChangesSince(history, 1, 6, 7);
    LHOLO_CHECK(changes && changes->empty()); // correctness-only revision
    LHOLO_CHECK(!lholo::projection::materialChangesSince(history, 3, 2, 6));
    LHOLO_CHECK(!lholo::projection::materialChangesSince(history, 1, 8, 7));

    LHOLO_CHECK(isShulkerInventoryContainer("minecraft:shulker_box"));
    LHOLO_CHECK(isShulkerInventoryContainer("minecraft:blue_shulker_box"));
    LHOLO_CHECK(!isShulkerInventoryContainer("minecraft:bundle"));
    ShulkerInventorySlotState slots{};
    LHOLO_CHECK(claimShulkerInventorySlot(slots, 0, 64));
    LHOLO_CHECK(!claimShulkerInventorySlot(slots, 0, 1));
    LHOLO_CHECK(!claimShulkerInventorySlot(slots, 27, 1));
    LHOLO_CHECK(!claimShulkerInventorySlot(slots, 1, 0));
    LHOLO_CHECK(inventoryCountAfterStack((std::numeric_limits<int>::max)() - 1, 64)
        == (std::numeric_limits<int>::max)());
    // 36 full shulker boxes (972 nested slots) plus 36 full 64-slot bundles
    // (2304) must all fit in one normal inventory read.
    int nestedBudget = kInventoryNestedSlotBudget;
    for (int box = 0; box < 36; ++box)
        LHOLO_CHECK(claimNestedInventorySlots(nestedBudget, 27, 27));
    for (int bundle = 0; bundle < 36; ++bundle)
        LHOLO_CHECK(claimNestedInventorySlots(nestedBudget, 64, 64));
    LHOLO_CHECK(nestedBudget == kInventoryNestedSlotBudget - 3276);
    LHOLO_CHECK(!claimNestedInventorySlots(nestedBudget, 65, 64) && nestedBudget == 820);
    LHOLO_CHECK(claimNestedInventorySlots(nestedBudget, 0, 64) && nestedBudget == 820);
    int exactBudget = 64;
    LHOLO_CHECK(claimNestedInventorySlots(exactBudget, 64, 64) && exactBudget == 0);
    LHOLO_CHECK(!claimNestedInventorySlots(exactBudget, 1, 64));
    LHOLO_CHECK(claimNestedInventorySlots(exactBudget, 0, 64) && exactBudget == 0);
    int negativeBudget = -1;
    LHOLO_CHECK(!claimNestedInventorySlots(negativeBudget, 0, 64) && negativeBudget == -1);
    LHOLO_CHECK(inventoryDepthAllowsExpansion(0));
    LHOLO_CHECK(inventoryDepthAllowsExpansion(kInventoryNestingDepthLimit - 1));
    LHOLO_CHECK(!inventoryDepthAllowsExpansion(kInventoryNestingDepthLimit));
    LHOLO_CHECK(!inventoryDepthAllowsExpansion(-1));
    std::array<bool, 64> storageSlots{};
    LHOLO_CHECK(claimInventorySlot(storageSlots, 63, 1));
    LHOLO_CHECK(!claimInventorySlot(storageSlots, 63, 1));
    LHOLO_CHECK(!claimInventorySlot(storageSlots, 64, 1));
    LHOLO_CHECK(!claimInventorySlot(storageSlots, -1, 1));
    LHOLO_CHECK(!claimInventorySlot(storageSlots, 0, 0));
    LHOLO_CHECK(!claimInventorySlot(storageSlots, 1, 128));

    InventoryItemCounts journalCounts{{"existing", 5}};
    InventoryCountJournal countJournal;
    {
        InventoryCountSavepoint outer(journalCounts, countJournal);
        countJournal.record(journalCounts, "existing")->second = 8;
        countJournal.record(journalCounts, "added")->second = 3;
        {
            InventoryCountSavepoint nested(journalCounts, countJournal);
            countJournal.record(journalCounts, "existing")->second = 10;
            countJournal.record(journalCounts, "nestedOnly")->second = 7;
        }
        LHOLO_CHECK(journalCounts.at("existing") == 8);
        LHOLO_CHECK(journalCounts.at("added") == 3);
        LHOLO_CHECK(!journalCounts.contains("nestedOnly"));
        outer.commit();
    }
    LHOLO_CHECK(journalCounts.at("existing") == 8 && journalCounts.at("added") == 3);
    LHOLO_CHECK(countJournal.savepoint() == 0);
    {
        InventoryCountSavepoint outer(journalCounts, countJournal);
        countJournal.record(journalCounts, "existing")->second = 12;
        countJournal.record(journalCounts, "later")->second = 4;
        {
            InventoryCountSavepoint nested(journalCounts, countJournal);
            countJournal.record(journalCounts, "added")->second = 9;
            nested.keep();
        }
    }
    LHOLO_CHECK(journalCounts.at("existing") == 8 && journalCounts.at("added") == 3);
    LHOLO_CHECK(!journalCounts.contains("later"));
    try {
        InventoryCountSavepoint transaction(journalCounts, countJournal);
        countJournal.record(journalCounts, "existing")->second = 20;
        countJournal.record(journalCounts, "exceptionKey")->second = 1;
        throw 0;
    } catch (int) {
    }
    LHOLO_CHECK(journalCounts.at("existing") == 8);
    LHOLO_CHECK(!journalCounts.contains("exceptionKey"));

    MaterialCount sameTypeWrongState;
    sameTypeWrongState.add(4,VerificationState::WrongState);
    LHOLO_CHECK(sameTypeWrongState.total==4 && sameTypeWrongState.correct==0
        && sameTypeWrongState.present==4 && sameTypeWrongState.remaining()==0);
    sameTypeWrongState.add(2,VerificationState::WrongType);
    LHOLO_CHECK(sameTypeWrongState.total==6 && sameTypeWrongState.present==4
        && sameTypeWrongState.remaining()==2);
    sameTypeWrongState.add(1,VerificationState::Correct);
    LHOLO_CHECK(sameTypeWrongState.total==7 && sameTypeWrongState.correct==1
        && sameTypeWrongState.present==5 && sameTypeWrongState.remaining()==2);
    sameTypeWrongState.add(2,VerificationState::Unknown);
    LHOLO_CHECK(sameTypeWrongState.remaining()==4);

    VerificationTally tally;
    for(int index=0;index<3;++index)tally.add(VerificationState::Correct,true);
    for(int index=0;index<2;++index)tally.add(VerificationState::Missing,true);
    tally.add(VerificationState::WrongType,true);
    for(int index=0;index<4;++index)tally.add(VerificationState::WrongState,true);
    for(int index=0;index<2;++index)tally.add(VerificationState::Extra,false);
    tally.add(VerificationState::Unknown,true);
    tally.add(VerificationState::Unknown,false);
    auto const hud=lholo::ui::verifierTallyBuildProgress(tally);
    LHOLO_CHECK(tally.total()==11 && tally.correct==3
        && tally.unknown==1 && tally.unknownAir==1);
    LHOLO_CHECK(hud.total==tally.total() && hud.visibleTotal==tally.total());
    LHOLO_CHECK(hud.placed==tally.correct && hud.visiblePlaced==tally.correct);
    LHOLO_CHECK(hud.wrongState==tally.wrongState
        && hud.wrongType==tally.wrongType && hud.extra==tally.extra);
    LHOLO_CHECK(hud.placed+hud.wrongState+hud.wrongType+tally.missing+tally.unknown
        ==hud.total);
}

void testMaterialDeltaLedger() {
    using namespace lholo::structure;
    using lholo::projection::MaterialProgressChange;
    constexpr std::size_t kCells = 512;
    std::vector<unsigned char> mask(kCells, 0);
    for (std::size_t index = 0; index < kCells; ++index) {
        if (index % 11 == 0) continue;
        mask[index] = index % 3 == 0 ? MaterialLiquidPresent : MaterialBodyPresent;
    }
    auto const bodyKey = [](std::size_t index) { return 1 + static_cast<int>(index % 7); };
    auto const liquidKey = [](std::size_t index) { return 1 + static_cast<int>(index % 5); };
    using Counts = std::map<int, int>;
    auto fullCounts = [&](std::vector<unsigned char> const& present) {
        std::pair<Counts, Counts> counts;
        for (std::size_t index = 0; index < present.size(); ++index) {
            if (materialStillNeeded(present[index], false)) ++counts.first[bodyKey(index)];
            if (materialStillNeeded(present[index], true)) ++counts.second[liquidKey(index)];
        }
        return counts;
    };

    auto counts = fullCounts(mask);
    LHOLO_CHECK(!counts.first.empty() && !counts.second.empty());
    std::vector<MaterialProgressChange> history;
    std::uint64_t baseRevision{};
    std::uint64_t previousRevision{};
    std::uint64_t revision{};
    std::uint32_t random = 0x9e3779b9u;
    auto nextRandom = [&] {
        random = random * 1664525u + 1013904223u;
        return random;
    };
    for (int round = 0; round < 200; ++round) {
        for (int edit = 0; edit < 8; ++edit) {
            auto const index = static_cast<std::size_t>(nextRandom()) % kCells;
            auto const before = mask[index];
            auto const after = before == 0
                ? static_cast<unsigned char>((edit & 1) ? MaterialBodyPresent : MaterialLiquidPresent)
                : static_cast<unsigned char>(0);
            if (before == after) continue;
            mask[index] = after;
            ++revision;
            lholo::projection::recordMaterialProgressChange(
                history, baseRevision, revision, {revision, index, before, after});
        }
        if (round % 17 == 0) ++revision; // correctness-only revision
        auto changes = lholo::projection::materialChangesSince(
            history, baseRevision, previousRevision, revision);
        LHOLO_CHECK(changes.has_value());
        if (!changes) break;
        for (auto const& change : *changes) {
            LHOLO_CHECK(applyMaterialPresenceChange(
                counts.first, counts.second,
                bodyKey(change.index), liquidKey(change.index),
                change.before, change.after));
        }
        auto const expected = fullCounts(mask);
        LHOLO_CHECK(counts == expected);
        previousRevision = revision;
    }

    // A transform/reset drops the change window. A consumer that published
    // before the reset must fall back to a full baseline, while a consumer
    // exactly at the reset revision can use the (empty) retained window.
    auto const olderThanReset = revision > 0 ? revision - 1 : 0;
    resetMaterialProgressHistory(history, baseRevision, revision);
    LHOLO_CHECK(!lholo::projection::materialChangesSince(
        history, baseRevision, olderThanReset, revision));
    auto const atReset = lholo::projection::materialChangesSince(
        history, baseRevision, revision, revision);
    LHOLO_CHECK(atReset && atReset->empty());

    // Simulate the reset mask: an all-missing baseline followed by changes must
    // converge to the same counts as a full recount.
    std::fill(mask.begin(), mask.end(), 0);
    counts = fullCounts(mask);
    previousRevision = revision;
    for (int round = 0; round < 40; ++round) {
        for (int edit = 0; edit < 3; ++edit) {
            auto const index = static_cast<std::size_t>(nextRandom()) % kCells;
            auto const before = mask[index];
            auto const after = before == 0
                ? static_cast<unsigned char>(MaterialBodyPresent)
                : static_cast<unsigned char>(0);
            mask[index] = after;
            ++revision;
            lholo::projection::recordMaterialProgressChange(
                history, baseRevision, revision, {revision, index, before, after});
        }
        auto changes = lholo::projection::materialChangesSince(
            history, baseRevision, previousRevision, revision);
        LHOLO_CHECK(changes.has_value());
        if (!changes) break;
        for (auto const& change : *changes) {
            LHOLO_CHECK(applyMaterialPresenceChange(
                counts.first, counts.second,
                bodyKey(change.index), liquidKey(change.index),
                change.before, change.after));
        }
        LHOLO_CHECK(counts == fullCounts(mask));
        previousRevision = revision;
    }

    // Bounded history: after truncation an older consumer is rejected, while a
    // consumer at the retained base can still apply the remaining window.
    std::vector<MaterialProgressChange> bounded;
    std::uint64_t boundedBase{};
    for (std::uint64_t rev = 1; rev <= 20; ++rev) {
        lholo::projection::recordMaterialProgressChange(
            bounded, boundedBase, rev, {rev, rev % 4, 0, MaterialBodyPresent}, 8);
    }
    LHOLO_CHECK(bounded.size() <= 8);
    LHOLO_CHECK(boundedBase == 16);
    LHOLO_CHECK(!lholo::projection::materialChangesSince(bounded, boundedBase, 0, 20));
    auto const retained = lholo::projection::materialChangesSince(
        bounded, boundedBase, boundedBase, 20);
    LHOLO_CHECK(retained && retained->size() == 4
        && retained->front().revision == 17 && retained->back().revision == 20);

    Counts deltaBody{{1, 1}};
    Counts deltaLiquid;
    LHOLO_CHECK(applyMaterialPresenceChange(
        deltaBody, deltaLiquid, 1, 1, 0, MaterialBodyPresent));
    LHOLO_CHECK(deltaBody.empty());
    LHOLO_CHECK(applyMaterialPresenceChange(
        deltaBody, deltaLiquid, 1, 1, MaterialBodyPresent, 0));
    LHOLO_CHECK(deltaBody.at(1) == 1);
    LHOLO_CHECK(!applyMaterialPresenceChange(
        deltaBody, deltaLiquid, 424242, 424242, 0, MaterialBodyPresent));
    LHOLO_CHECK(adjustMaterialCount(deltaBody, 1, false));
    LHOLO_CHECK(deltaBody.empty());
    LHOLO_CHECK(!adjustMaterialCount(deltaBody, 1, false));

    // Availability unknown must fail the grab closed instead of assuming zero.
    std::vector<lholo::structure::detail::MaterialRequirement> rows(1);
    rows[0].itemId = "minecraft:stone";
    rows[0].count = 10;
    std::map<std::string, int> inventory{{"minecraft:stone", 2}};
    LHOLO_CHECK(lholo::structure::detail::computeGrabBudget(rows, inventory, false).empty());
    auto const budget = lholo::structure::detail::computeGrabBudget(rows, inventory, true);
    LHOLO_CHECK(budget.size() == 1 && budget.at("minecraft:stone") == 8);

    using lholo::structure::detail::MaterialGrabBlockPos;
    using lholo::structure::detail::MaterialGrabTarget;
    using lholo::structure::detail::materialGrabTargetContains;
    using lholo::structure::detail::materialGrabTargetMatches;
    MaterialGrabTarget grabTarget{};
    grabTarget.primary={10,64,-3};
    using lholo::structure::detail::ChestPairInfo;
    int firstChest{},secondChest{};
    ChestPairInfo aChest{&firstChest,&secondChest,{11,64,-3},2,true};
    ChestPairInfo bChest{&secondChest,&firstChest,grabTarget.primary,2,false};
    auto buildGrab=[&]{return makeGrabTarget(grabTarget,[&](auto pos){
        return pos==grabTarget.primary?aChest:bChest;
    });};
    grabTarget=buildGrab();
    LHOLO_CHECK(grabTarget.hasDoubleChestPartner);
    bChest.direction=0;
    LHOLO_CHECK(!buildGrab().hasDoubleChestPartner);
    bChest.direction=aChest.direction=1;
    LHOLO_CHECK(!buildGrab().hasDoubleChestPartner);
    bChest.direction=aChest.direction=2;
    bChest.paired=nullptr;
    LHOLO_CHECK(!buildGrab().hasDoubleChestPartner);
    aChest.paired=nullptr;
    LHOLO_CHECK(!buildGrab().hasDoubleChestPartner);
    grabTarget.actorRuntimeId=42;
    grabTarget.worldGeneration=7;
    grabTarget.dimension=1;
    LHOLO_CHECK(materialGrabTargetMatches(grabTarget,{10,64,-3},42,7,1));
    LHOLO_CHECK(materialGrabTargetMatches(grabTarget,{11,64,-3},42,7,1));
    LHOLO_CHECK(!materialGrabTargetMatches(grabTarget,{12,64,-3},42,7,1));
    LHOLO_CHECK(!materialGrabTargetMatches(grabTarget,{10,64,-3},43,7,1));
    LHOLO_CHECK(!materialGrabTargetMatches(grabTarget,{10,64,-3},42,8,1));
    LHOLO_CHECK(!materialGrabTargetMatches(grabTarget,{10,64,-3},42,7,0));
    grabTarget.hasDoubleChestPartner=false;
    LHOLO_CHECK(!materialGrabTargetContains(grabTarget,{11,64,-3}));

    using lholo::structure::detail::MaterialGrabOpenContext;
    using lholo::structure::detail::MaterialGrabOpenDecision;
    using lholo::structure::detail::decideMaterialGrabOpen;
    MaterialGrabOpenContext open{true,true,true,true,true,true};
    LHOLO_CHECK(decideMaterialGrabOpen(open)==MaterialGrabOpenDecision::Accept);
    LHOLO_CHECK(decideMaterialGrabOpen({})==MaterialGrabOpenDecision::Ignore);
    // A refused/delayed A leaves no armed request that can consume B.
    open.targetMatches=false;
    LHOLO_CHECK(decideMaterialGrabOpen(open)==MaterialGrabOpenDecision::Reject);
    LHOLO_CHECK(decideMaterialGrabOpen({})==MaterialGrabOpenDecision::Ignore);
    open={true,true,true,true,true,true};
    open.chordPressed=false;
    LHOLO_CHECK(decideMaterialGrabOpen(open)==MaterialGrabOpenDecision::Reject);
    open={true,true,false,true,true,true};
    LHOLO_CHECK(decideMaterialGrabOpen(open)==MaterialGrabOpenDecision::Reject);
    open={true,true,true,false,true,true};
    LHOLO_CHECK(decideMaterialGrabOpen(open)==MaterialGrabOpenDecision::Reject);
    open={true,true,true,true,false,true};
    LHOLO_CHECK(decideMaterialGrabOpen(open)==MaterialGrabOpenDecision::Reject);
    // Double-chest partner coordinates are accepted only for the same owner.
    grabTarget.hasDoubleChestPartner=true;
    open={true,true,true,true,
        materialGrabTargetMatches(grabTarget,{11,64,-3},42,7,1),true};
    LHOLO_CHECK(decideMaterialGrabOpen(open)==MaterialGrabOpenDecision::Accept);
    open.ownerMatches=materialGrabTargetMatches(grabTarget,{11,64,-3},42,7,0);
    LHOLO_CHECK(decideMaterialGrabOpen(open)==MaterialGrabOpenDecision::Reject);

    lholo::structure::detail::MaterialHudSnapshot snapshot{};
    LHOLO_CHECK(snapshot.availabilityComplete);
}

void testHotkeyFormat() {

    LHOLO_CHECK(lholo::ui::isModifierKey(VK_CONTROL));
    LHOLO_CHECK(lholo::ui::isModifierKey(VK_MENU));
    LHOLO_CHECK(lholo::ui::isModifierKey(VK_LWIN));
    LHOLO_CHECK(!lholo::ui::isModifierKey('A'));
    // Compare against the table rather than against literals: these assertions
    // cover name formatting, while the wording follows the selected language.
    using lholo::i18n::TextKey;
    LHOLO_CHECK(lholo::ui::hotkeyName(0) == lholo::i18n::tr(TextKey::KeyNotSet));
    LHOLO_CHECK(lholo::ui::hotkeyName(VK_MBUTTON) == lholo::i18n::tr(TextKey::KeyMouseMiddle));
    LHOLO_CHECK(lholo::ui::hotkeyName(VK_XBUTTON1) == lholo::i18n::tr(TextKey::KeyMouseSide1));
    LHOLO_CHECK(lholo::ui::hotkeyName(VK_XBUTTON2) == lholo::i18n::tr(TextKey::KeyMouseSide2));
    LHOLO_CHECK(lholo::ui::hotkeyChordName(0, 0) == lholo::i18n::tr(TextKey::KeyNotSet));
    auto const chord = lholo::ui::hotkeyChordName(lholo::ui::kHotkeyModifierControl, 'M');
    LHOLO_CHECK(chord.rfind("Ctrl + ", 0) == 0);
    LHOLO_CHECK(chord.size() > 7);
    // Match the native keyboard-layout name for extended navigation/numpad
    // keys. Literals would incorrectly tie this check to one system language.
    for (auto const key : {VK_PRIOR, VK_NEXT, VK_END, VK_HOME, VK_INSERT, VK_DIVIDE, VK_NUMLOCK}) {
        auto const scan = MapVirtualKeyW(static_cast<unsigned int>(key), MAPVK_VK_TO_VSC);
        wchar_t expectedWide[128]{};
        auto const length = GetKeyNameTextW(static_cast<LONG>((scan << 16) | (1U << 24)),
            expectedWide, static_cast<int>(std::size(expectedWide)));
        LHOLO_CHECK(length > 0);
        auto const bytes = WideCharToMultiByte(CP_UTF8, 0, expectedWide, length, nullptr, 0, nullptr, nullptr);
        std::string expected(static_cast<std::size_t>((std::max)(0, bytes)), '\0');
        if (bytes > 0) WideCharToMultiByte(CP_UTF8, 0, expectedWide, length, expected.data(), bytes, nullptr, nullptr);
        auto const actual = lholo::ui::hotkeyName(static_cast<unsigned int>(key));
        if (actual != expected) std::fprintf(stderr, "extended key 0x%02X actual='%s' expected='%s'\n",
            key, actual.c_str(), expected.c_str());
        LHOLO_CHECK(bytes > 0 && actual == expected);
    }

    // The projection-offset modifier chord is a first-class, human-readable
    // binding: every mask renders, and the empty mask stays empty.
    LHOLO_CHECK(lholo::ui::modifierChordName(0).empty());
    LHOLO_CHECK(lholo::ui::modifierChordName(lholo::ui::kHotkeyModifierControl) == "Ctrl + ");
    LHOLO_CHECK(lholo::ui::modifierChordName(lholo::ui::kHotkeyModifierAlt) == "Alt + ");
    LHOLO_CHECK(lholo::ui::modifierChordName(lholo::ui::kHotkeyModifierShift) == "Shift + ");
    LHOLO_CHECK(lholo::ui::modifierChordName(
        lholo::ui::kHotkeyModifierControl | lholo::ui::kHotkeyModifierAlt) == "Ctrl + Alt + ");
    LHOLO_CHECK(lholo::ui::hotkeyChordName(lholo::ui::kHotkeyModifierAlt, 'M')
        == "Alt + " + lholo::ui::hotkeyName('M'));

    // No binding may surface a raw VK number. Unmappable keys use the localized
    // unknown-key label instead, which is what keeps JIS/IME keys readable.
    for (unsigned int key = 1; key < 256; ++key) {
        auto const name = lholo::ui::hotkeyName(key);
        if (name.empty() || name.find("VK 0x") != std::string::npos) {
            std::fprintf(stderr, "raw/empty hotkey name for VK 0x%02X: '%s'\n", key, name.c_str());
        }
        LHOLO_CHECK(!name.empty());
        LHOLO_CHECK(name.find("VK 0x") == std::string::npos);
    }
    // Keys that are specifically meaningful on a JIS layout must still resolve
    // to a readable layout name through GetKeyNameTextW.
    for (auto const key : {VK_OEM_1, VK_OEM_PLUS, VK_OEM_COMMA, VK_OEM_MINUS,
             VK_OEM_PERIOD, VK_OEM_2, VK_OEM_3, VK_OEM_4, VK_OEM_5, VK_OEM_6,
             VK_OEM_7, VK_OEM_102}) {
        auto const name = lholo::ui::hotkeyName(static_cast<unsigned int>(key));
        if (name == lholo::i18n::tr(TextKey::KeyUnknown)) {
            std::fprintf(stderr, "OEM key 0x%02X has no layout name\n", key);
        }
        LHOLO_CHECK(!name.empty() && name != lholo::i18n::tr(TextKey::KeyNotSet));
    }
}

void testViewMoveBasis() {
    using lholo::input::HotkeyId;
    using lholo::input::viewForwardStep;
    using lholo::input::viewRelativeMoveStep;

    // Facing follows the game's yaw convention: 0 = south (+Z), 90 = west (-X),
    // 180 = north (-Z), -90 = east (+X). Left and right are the facing turned a
    // quarter turn, so facing north puts east on the right and facing east puts
    // south on the right.
    auto const south = viewRelativeMoveStep(HotkeyId::MoveForward, 0.0f);
    LHOLO_CHECK(south.valid && south.dx == 0 && south.dy == 0 && south.dz == 1);
    auto const southBackward = viewRelativeMoveStep(HotkeyId::MoveBackward, 0.0f);
    LHOLO_CHECK(southBackward.valid && southBackward.dz == -1);
    auto const southRight = viewRelativeMoveStep(HotkeyId::MoveRight, 0.0f);
    LHOLO_CHECK(southRight.valid && southRight.dx == -1 && southRight.dz == 0);
    auto const southLeft = viewRelativeMoveStep(HotkeyId::MoveLeft, 0.0f);
    LHOLO_CHECK(southLeft.valid && southLeft.dx == 1 && southLeft.dz == 0);

    auto const north = viewRelativeMoveStep(HotkeyId::MoveForward, 180.0f);
    LHOLO_CHECK(north.valid && north.dx == 0 && north.dz == -1);
    auto const northRight = viewRelativeMoveStep(HotkeyId::MoveRight, 180.0f);
    LHOLO_CHECK(northRight.valid && northRight.dx == 1 && northRight.dz == 0);

    auto const east = viewRelativeMoveStep(HotkeyId::MoveForward, -90.0f);
    LHOLO_CHECK(east.valid && east.dx == 1 && east.dz == 0);
    auto const eastRight = viewRelativeMoveStep(HotkeyId::MoveRight, -90.0f);
    LHOLO_CHECK(eastRight.valid && eastRight.dx == 0 && eastRight.dz == 1);

    auto const west = viewRelativeMoveStep(HotkeyId::MoveForward, 90.0f);
    LHOLO_CHECK(west.valid && west.dx == -1 && west.dz == 0);
    auto const westRight = viewRelativeMoveStep(HotkeyId::MoveRight, 90.0f);
    LHOLO_CHECK(westRight.valid && westRight.dx == 0 && westRight.dz == -1);

    // Only the dominant axis steps: 30 degrees still moves along Z, 60 degrees
    // moves along X, and an exactly diagonal facing resolves to X.
    auto const shallow = viewRelativeMoveStep(HotkeyId::MoveForward, 30.0f);
    LHOLO_CHECK(shallow.valid && shallow.dx == 0 && shallow.dz == 1);
    auto const steep = viewRelativeMoveStep(HotkeyId::MoveForward, 60.0f);
    LHOLO_CHECK(steep.valid && steep.dx == -1 && steep.dz == 0);
    auto const diagonal = viewRelativeMoveStep(HotkeyId::MoveForward, 45.0f);
    LHOLO_CHECK(diagonal.valid && diagonal.dx == -1 && diagonal.dz == 0);
    // Facing north-east (-135) and stepping backward faces south-west, which the
    // dominant-axis rule resolves to west on the X axis.
    auto const diagonalBackward = viewRelativeMoveStep(HotkeyId::MoveBackward, -135.0f);
    LHOLO_CHECK(diagonalBackward.valid && diagonalBackward.dx == -1 && diagonalBackward.dz == 0);

    // The vertical slots stay on the world Y axis whatever the facing is.
    auto const up = viewRelativeMoveStep(HotkeyId::MoveUp, 45.0f);
    LHOLO_CHECK(up.valid && up.dx == 0 && up.dy == 1 && up.dz == 0);
    auto const down = viewRelativeMoveStep(HotkeyId::MoveDown, 203.0f);
    LHOLO_CHECK(down.valid && down.dx == 0 && down.dy == -1 && down.dz == 0);

    // Pitch never participates: every facing yields a usable step, the four
    // horizontal slots stay horizontal and change exactly one coordinate.
    float const yaws[]{0.0f, 45.0f, 90.0f, 135.0f, 180.0f, -135.0f, -90.0f, -45.0f, 359.5f};
    for (auto const yaw : yaws) {
        for (auto const move : {HotkeyId::MoveLeft, HotkeyId::MoveRight,
                                HotkeyId::MoveForward, HotkeyId::MoveBackward}) {
            auto const step = viewRelativeMoveStep(move, yaw);
            LHOLO_CHECK(step.valid);
            LHOLO_CHECK(step.dy == 0);
            LHOLO_CHECK((step.dx != 0) != (step.dz != 0));
        }
        LHOLO_CHECK(viewRelativeMoveStep(HotkeyId::MoveUp, yaw).valid);
        LHOLO_CHECK(viewRelativeMoveStep(HotkeyId::MoveDown, yaw).valid);
    }
    // Slots that are not move slots have no direction to produce.
    LHOLO_CHECK(!viewRelativeMoveStep(HotkeyId::Gui, 0.0f).valid);
    LHOLO_CHECK(!viewRelativeMoveStep(HotkeyId::LayerIncrease, 0.0f).valid);

    // The fixed Alt+wheel gesture keeps its own rule: pitch participates and a
    // diagonal view still produces a diagonal step.
    auto const ahead = viewForwardStep(0.0f, 0.0f, -1.0f, 1);
    LHOLO_CHECK(ahead.valid && ahead.dx == 0 && ahead.dy == 0 && ahead.dz == -1);
    auto const aheadAndDown = viewForwardStep(0.0f, -0.5f, -0.5f, 1);
    LHOLO_CHECK(aheadAndDown.valid && aheadAndDown.dy == -1 && aheadAndDown.dz == -1);
    auto const diagonalWheel = viewForwardStep(0.707f, 0.0f, -0.707f, 1);
    LHOLO_CHECK(diagonalWheel.valid && diagonalWheel.dx == 1 && diagonalWheel.dz == -1);
    auto const twoNotches = viewForwardStep(0.0f, 1.0f, 0.0f, 2);
    LHOLO_CHECK(twoNotches.valid && twoNotches.dy == 2);
    LHOLO_CHECK(!viewForwardStep(0.0f, 0.0f, 0.0f, 1).valid);
    LHOLO_CHECK(!viewForwardStep(0.0f, 0.0f, -1.0f, 0).valid);
    for (auto const invalid : {std::numeric_limits<float>::quiet_NaN(),
            std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
            (std::numeric_limits<float>::max)()}) {
        LHOLO_CHECK(!viewForwardStep(invalid, 0.f, 0.f, 1).valid);
        LHOLO_CHECK(!viewForwardStep(0.f, invalid, 0.f, 1).valid);
        LHOLO_CHECK(!viewForwardStep(0.f, 0.f, invalid, 1).valid);
    }
    for (auto const yaw : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        LHOLO_CHECK(!viewRelativeMoveStep(HotkeyId::MoveForward, yaw).valid);
        LHOLO_CHECK(!viewRelativeMoveStep(HotkeyId::MoveLeft, yaw).valid);
        LHOLO_CHECK(viewRelativeMoveStep(HotkeyId::MoveUp, yaw).dy == 1);
    }
    auto const minimum = (std::numeric_limits<int>::min)();
    auto const maximum = (std::numeric_limits<int>::max)();
    LHOLO_CHECK(viewForwardStep(1.f, 0.f, 0.f, minimum).dx == minimum);
    LHOLO_CHECK(viewForwardStep(-1.f, 0.f, 0.f, maximum).dx == -maximum);
    LHOLO_CHECK(!viewForwardStep(-1.f, 0.f, 0.f, minimum).valid);
    LHOLO_CHECK(!viewForwardStep(2.f, 0.f, 0.f, maximum).valid);
}

void testHookLifecycle() {
    using namespace lholo::app::hook_lifecycle;

    LHOLO_CHECK(state() == State::Disabled);
    LHOLO_CHECK(beginEnable());
    LHOLO_CHECK(isRunning());

    {
        DetourGuard runningGuard;
        LHOLO_CHECK(static_cast<bool>(runningGuard));

        beginQuiesce();
        LHOLO_CHECK(state() == State::Quiescing);
        LHOLO_CHECK(!isRunning());

        // A nested LHolo detour on the already-admitted thread stays inside
        // the outer lease even after quiescing starts; rejecting it mid-stack
        // could leave the outer callback only partially executed.
        DetourGuard nestedGuard;
        LHOLO_CHECK(static_cast<bool>(nestedGuard));
        LHOLO_CHECK(insideDetour());
    }

    // New top-level entries are origin-only once the admitted outer detour exits,
    // but they still hold a DLL-lifetime lease until their origin call returns.
    {
        DetourGuard blockedAfterQuiesce;
        LHOLO_CHECK(!static_cast<bool>(blockedAfterQuiesce));
        LHOLO_CHECK(insideDetour());
        {
            DetourGuard nestedBlockedAfterQuiesce;
            LHOLO_CHECK(!static_cast<bool>(nestedBlockedAfterQuiesce));
        }
        markDisabled();
        LHOLO_CHECK(state() == State::Quiescing);
    }
    LHOLO_CHECK(!insideDetour());

    waitForQuiescence();
    markDisabled();
    LHOLO_CHECK(state() == State::Disabled);

    // Re-enable after a complete teardown must be valid and deterministic.
    LHOLO_CHECK(beginEnable());
    beginQuiesce();
    waitForQuiescence();
    markDisabled();
    LHOLO_CHECK(state() == State::Disabled);

    // Race fresh admissions against closure, then observe the actual bodies
    // after Running drain. Nested queries must inherit the outer decision in
    // both phases, and the next session must start only after every entry ends.
    for (unsigned round = 0; round < 32; ++round) {
        LHOLO_CHECK(beginEnable());
        std::atomic_uint ready{}, liveBodies{}, mismatches{};
        std::atomic_bool release{}, closed{};
        std::array<std::thread, 4> callbacks;
        for (auto& callback : callbacks) {
            callback = std::thread([&] {
                ready.fetch_add(1, std::memory_order_acq_rel);
                ready.notify_all();
                release.wait(false, std::memory_order_acquire);
                for (unsigned visit = 0; visit < 512; ++visit) {
                    bool const alreadyClosed = closed.load(std::memory_order_acquire);
                    DetourGuard outer;
                    bool const running = static_cast<bool>(outer);
                    if (running) liveBodies.fetch_add(1, std::memory_order_acq_rel);
                    DetourGuard nested;
                    if (static_cast<bool>(nested) != running || !insideDetour()
                        || (alreadyClosed && running)) {
                        mismatches.fetch_add(1, std::memory_order_relaxed);
                    }
                    if (running) liveBodies.fetch_sub(1, std::memory_order_acq_rel);
                }
            });
        }
        for (;;) {
            auto const entered = ready.load(std::memory_order_acquire);
            if (entered == callbacks.size()) break;
            ready.wait(entered, std::memory_order_acquire);
        }
        release.store(true, std::memory_order_release);
        release.notify_all();
        beginQuiesce();
        closed.store(true, std::memory_order_release);
        waitForRunningCallbacks();
        LHOLO_CHECK(liveBodies.load(std::memory_order_acquire) == 0);
        for (auto& callback : callbacks) callback.join();
        waitForQuiescence();
        markDisabled();
        LHOLO_CHECK(mismatches.load(std::memory_order_acquire) == 0);
        LHOLO_CHECK(state() == State::Disabled);
    }
}

void testBlockPlacementRules() {
    using lholo::block::placeableBaseName;
    using lholo::block::materialKey;
    LHOLO_CHECK(placeableBaseName("minecraft:lit_redstone_lamp") == "minecraft:redstone_lamp");
    LHOLO_CHECK(placeableBaseName("minecraft:powered_repeater") == "minecraft:unpowered_repeater");
    LHOLO_CHECK(placeableBaseName("minecraft:stone") == "minecraft:stone");
    LHOLO_CHECK(materialKey("minecraft:powered_repeater") == "item:minecraft:repeater");
    LHOLO_CHECK(materialKey("minecraft:flowing_water") == "minecraft:water");
    LHOLO_CHECK(materialKey("minecraft:moving_block").empty());
}

void testJavaTextComponents() {
    using lholo::structure::detail::javaTextComponentToPlainText;
    LHOLO_CHECK(javaTextComponentToPlainText(R"("Launch")") == "Launch");
    LHOLO_CHECK(javaTextComponentToPlainText(R"({"text":"X","extra":[{"text":" count"}]})") == "X count");
    LHOLO_CHECK(javaTextComponentToPlainText(R"(["A",{"text":"B"}])") == "AB");
    LHOLO_CHECK(javaTextComponentToPlainText(R"({"translate":"block.minecraft.oak_sign"})")
                == "block.minecraft.oak_sign");
    LHOLO_CHECK(javaTextComponentToPlainText("not json") == "not json");
    std::string deepArray(30000, '[');
    deepArray += R"("deep")";
    deepArray.append(30000, ']');
    LHOLO_CHECK(deepArray.size() <= 65535);
    LHOLO_CHECK(javaTextComponentToPlainText(deepArray) == "deep");
    std::string deepExtra;
    for (int depth = 0; depth < 2500; ++depth) deepExtra += R"({"text":"a","extra":[)";
    deepExtra += R"("tail")";
    for (int depth = 0; depth < 2500; ++depth) deepExtra += "]}";
    LHOLO_CHECK(deepExtra.size() <= 65535);
    LHOLO_CHECK(javaTextComponentToPlainText(deepExtra) == std::string(2500, 'a') + "tail");
}

void testI18n() {
    using namespace lholo::i18n;

    // Every locale discovered by the generated registry must parse and cover
    // every key: this is the runtime successor of the old compile-time check.
    initLanguageStore();
    auto const available = languages();
    LHOLO_CHECK(available.size() >= 2);

    auto const chinese = languageFromCode("zh_CN");
    auto const japanese = languageFromCode("ja_JP");
    auto const english = languageFromCode("en_US");
    LHOLO_CHECK(chinese != kInvalidLanguage);
    LHOLO_CHECK(japanese != kInvalidLanguage);
    LHOLO_CHECK(english != kInvalidLanguage);
    LHOLO_CHECK(defaultLanguage() == japanese);
    LHOLO_CHECK(languageFromCode("missing_LOCALE") == kInvalidLanguage);

    for (std::size_t index = 0; index < available.size(); ++index) {
        auto const candidate = static_cast<Language>(index);
        auto const stats = languageStats(candidate);
        LHOLO_CHECK(stats.parsed);
        LHOLO_CHECK(stats.metadataValid);
        LHOLO_CHECK(stats.missing == 0);
        LHOLO_CHECK(stats.unknown == 0);
        LHOLO_CHECK(stats.nonString == 0);
        LHOLO_CHECK(stats.empty == 0);
        LHOLO_CHECK(!available[index].code.empty());
        LHOLO_CHECK(!available[index].displayName.empty());
    }

    // Every key resolves to text in every language; every key except the "no
    // message" sentinel must carry actual wording.
    for (std::size_t index = 0; index < kTextKeyCount; ++index) {
        auto const key = static_cast<TextKey>(index);
        for (std::size_t languageIndex = 0; languageIndex < available.size(); ++languageIndex) {
            auto const candidate = static_cast<Language>(languageIndex);
            auto const* text = tr(key, candidate);
            LHOLO_CHECK(text != nullptr);
            LHOLO_CHECK(key == TextKey::None ? *text == '\0' : *text != '\0');
        }
    }
    // The sentinel is the platform zero value, so a default-constructed message
    // renders as nothing instead of an unrelated entry declared first.
    LHOLO_CHECK(static_cast<std::uint16_t>(TextKey::None) == 0);
    LHOLO_CHECK(format(Message{}) == std::string{});
    // Out-of-range keys resolve to an empty string instead of null or garbage.
    LHOLO_CHECK(tr(static_cast<TextKey>(kTextKeyCount)) != nullptr);
    LHOLO_CHECK(*tr(static_cast<TextKey>(kTextKeyCount)) == '\0');

    // Every language must declare the same placeholders as the default locale.
    // A translation that drops or adds one would consume arguments that are not
    // there (or silently ignore one that is).
    auto const placeholders = [](std::string_view text) {
        std::size_t count = 0;
        for (std::size_t index = 0; index < text.size(); ++index) {
            if (text[index] != '%') continue;
            auto cursor = index + 1;
            while (cursor < text.size()
                   && (std::isdigit(static_cast<unsigned char>(text[cursor]))
                       || text[cursor] == 'l' || text[cursor] == 'h'
                       || text[cursor] == 'z' || text[cursor] == '.'
                       || text[cursor] == '-')) {
                ++cursor;
            }
            if (cursor < text.size()
                && std::string_view{"diufsgxXc"}.find(text[cursor])
                    != std::string_view::npos) {
                ++count;
                index = cursor;
            }
        }
        return count;
    };
    for (std::size_t index = 0; index < kTextKeyCount; ++index) {
        auto const key = static_cast<TextKey>(index);
        auto const expected = placeholders(tr(key, japanese));
        for (std::size_t languageIndex = 0; languageIndex < available.size(); ++languageIndex) {
            LHOLO_CHECK(
                placeholders(tr(key, static_cast<Language>(languageIndex))) == expected
            );
        }
    }

    // Switching the active language by index or stable code changes lookups and
    // is reversible. An unknown code falls back to Japanese in this fork.
    setLanguage(japanese);
    auto const japaneseClose = std::string{tr(TextKey::MenuClose)};
    setLanguage(chinese);
    auto const chineseClose = std::string{tr(TextKey::MenuClose)};
    setLanguage(english);
    auto const englishClose = std::string{tr(TextKey::MenuClose)};
    LHOLO_CHECK(chineseClose != englishClose);
    LHOLO_CHECK(std::string{tr(TextKey::MenuClose, chinese)} == chineseClose);
    LHOLO_CHECK(std::string{tr(TextKey::MenuClose, english)} == englishClose);
    LHOLO_CHECK(setLanguageByCode("en_US"));
    LHOLO_CHECK(language() == english);
    LHOLO_CHECK(!setLanguageByCode("missing_LOCALE"));
    LHOLO_CHECK(language() == japanese);
    LHOLO_CHECK(std::string{tr(TextKey::MenuClose)} == japaneseClose);

    // Language names are shown in their own language, never translated.
    LHOLO_CHECK(std::string{languageName(english)} == available[english].displayName);
    LHOLO_CHECK(std::string{languageName(chinese)} == available[chinese].displayName);
    LHOLO_CHECK(std::string{languageName(japanese)} == available[japanese].displayName);

    // Messages keep their arguments and follow the active language.
    setLanguage(english);
    auto const englishFailure = format(Message{TextKey::StatusLoadFailed, {"boom"}});
    LHOLO_CHECK(englishFailure.find("boom") != std::string::npos);
    setLanguage(chinese);
    auto const chineseFailure = format(Message{TextKey::StatusLoadFailed, {"boom"}});
    LHOLO_CHECK(chineseFailure != englishFailure);
    LHOLO_CHECK(chineseFailure.find("boom") != std::string::npos);
    // A message without arguments renders its pattern unchanged.
    auto const plain = format(Message{TextKey::StatusProjectionClosed});
    LHOLO_CHECK(!plain.empty());
    LHOLO_CHECK(plain == std::string{tr(TextKey::StatusProjectionClosed)});
    // Extra arguments are ignored and a pattern without placeholders is never
    // interpreted as a printf format string.
    LHOLO_CHECK(format(Message{TextKey::StatusProjectionClosed, {"extra"}}) == plain);
}

} // namespace

static void testLoadOriginSnapshot() {
    lholo::structure::detail::ClientViewState view;
    int level=1, dimension=2, newWorld=3;
    auto const captured=std::array<int,3>{14,63,-8};
    view.publish(&level,&dimension,90.0f,{1.0f,0.0f,0.0f},
                 true,12345,captured);
    auto const first=view.snapshot();
    LHOLO_CHECK(first && first->projectionAnchor==captured);
    view.publish(&level,&dimension,180.0f,{0.0f,0.0f,1.0f},
                 true,12346,std::array<int,3>{500,70,500});
    auto const later=view.snapshot();
    LHOLO_CHECK(later && first->projectionAnchor!=later->projectionAnchor);
    LHOLO_CHECK(first->worldEpoch==later->worldEpoch);
    view.publish(&newWorld,&dimension,0.0f,{0.0f,0.0f,1.0f},true,12347);
    auto const next=view.snapshot();
    LHOLO_CHECK(next && next->worldEpoch!=first->worldEpoch);
    LHOLO_CHECK(next && !next->projectionAnchor);
    view.invalidate();
    LHOLO_CHECK(!view.snapshot());
}

int runProjectionCullingTests();
int runProjectionDrawCacheTests();
int runOverlayRenderingTests();

void testDiodeVirtualAirNeighborhood() {
    using lholo::projection::detail::inVirtualAirNeighborhood;
    // Three equal west-facing repeater states in rocketcrafter.mcstructure
    // at [2,1,10], [2,1,12], [2,1,14]. All must sample empty cells as
    // projected air, not the actual world behind the hologram.
    for (int z : {10, 12, 14}) {
        LHOLO_CHECK(inVirtualAirNeighborhood(2, 1, z, 2, 1, z));
        LHOLO_CHECK(inVirtualAirNeighborhood(4, 3, z + 2, 2, 1, z));
        LHOLO_CHECK(inVirtualAirNeighborhood(0, -1, z - 2, 2, 1, z));
        LHOLO_CHECK(!inVirtualAirNeighborhood(5, 1, z, 2, 1, z));
        LHOLO_CHECK(!inVirtualAirNeighborhood(2, 1, z + 3, 2, 1, z));
    }
    LHOLO_CHECK(inVirtualAirNeighborhood(-1000000, 3, -1000000,
                                         -1000000, 3, -1000000));
    LHOLO_CHECK(!inVirtualAirNeighborhood(-999997, 3, -1000000,
                                          -1000000, 3, -1000000));
    LHOLO_CHECK(!inVirtualAirNeighborhood(0, 0, 0, 0, 0, 0, -1));
}

void testDiodeCurrentShapeIsolation() {
    struct FakeNativeTessellator {
        bool mCurrentShapeSet{true};
        void const* mCurrentShapeBlock{reinterpret_cast<void const*>(0x1)};
    } renderer;
    using lholo::projection::detail::ScopedDiodeCurrentShape;
    {
        ScopedDiodeCurrentShape noChange{renderer, false};
        LHOLO_CHECK(renderer.mCurrentShapeSet);
        LHOLO_CHECK(renderer.mCurrentShapeBlock != nullptr);
    }
    LHOLO_CHECK(renderer.mCurrentShapeSet);
    {
        ScopedDiodeCurrentShape reset{renderer, true};
        LHOLO_CHECK(!renderer.mCurrentShapeSet);
        LHOLO_CHECK(renderer.mCurrentShapeBlock == nullptr);
        // Simulate native shape calculation retaining a different full
        // block on exit. Next diode must not inherit these values.
        renderer.mCurrentShapeSet = true;
        renderer.mCurrentShapeBlock = reinterpret_cast<void const*>(0x1);
    }
    LHOLO_CHECK(!renderer.mCurrentShapeSet);
    LHOLO_CHECK(renderer.mCurrentShapeBlock == nullptr);
}

void testRedstoneNativeRenderPass() {
    using lholo::projection::detail::isRedstoneDiodeNativeModel;
    using lholo::projection::detail::diodeNeedsNativeExtraFlag;
    using lholo::projection::detail::diodeNeedsDoubleSidedGhostMaterial;
    using lholo::projection::detail::useNativeBlockCalculationCache;
    for (auto name : {"minecraft:powered_repeater", "minecraft:unpowered_repeater",
                      "minecraft:powered_comparator", "minecraft:unpowered_comparator"}) {
        LHOLO_CHECK(isRedstoneDiodeNativeModel(name));
        LHOLO_CHECK(!diodeNeedsNativeExtraFlag(name, false));
        LHOLO_CHECK(diodeNeedsNativeExtraFlag(name, true));
        LHOLO_CHECK(!useNativeBlockCalculationCache(name));
        LHOLO_CHECK(diodeNeedsDoubleSidedGhostMaterial(name, true));
        LHOLO_CHECK(!diodeNeedsDoubleSidedGhostMaterial(name, false));
    }
    for (auto name : {"minecraft:observer", "minecraft:piston",
                      "minecraft:redstone_wire", "minecraft:stone", "custom:repeater"}) {
        LHOLO_CHECK(!isRedstoneDiodeNativeModel(name));
        LHOLO_CHECK(!diodeNeedsNativeExtraFlag(name, false));
        LHOLO_CHECK(!diodeNeedsNativeExtraFlag(name, true));
        LHOLO_CHECK(useNativeBlockCalculationCache(name));
        LHOLO_CHECK(!diodeNeedsDoubleSidedGhostMaterial(name, true));
    }
}

void testUnifiedMaterialLedger() {
    using namespace lholo::structure;
    using namespace lholo::structure::detail;
    for(unsigned required=1;required<=8;++required){
        auto unknown=observedUnits(required,0,false);
        LHOLO_CHECK(unknown.unknown==required && unknown.confirmedRemaining()==0);
        for(unsigned actual=0;actual<=8;++actual){
            auto const value=materialObservation(actual,true);
            auto const body=observedUnits(required,value,false);
            LHOLO_CHECK(materialObserved(value));
            LHOLO_CHECK(body.total==required && body.placed==(std::min)(required,actual));
            LHOLO_CHECK(body.remaining()==required-(std::min)(required,actual) && body.unknown==0);
            LHOLO_CHECK(observedUnits(1,value,true).remaining()==0);
        }
    }
    LHOLO_CHECK((pairedUnits(0,0)==MaterialUnits{1,0,1}));
    LHOLO_CHECK((pairedUnits(materialObservation(0,false),0)==MaterialUnits{1,0,1}));
    LHOLO_CHECK((pairedUnits(materialObservation(1,false),0)==MaterialUnits{1,1,0}));
    LHOLO_CHECK((pairedUnits(materialObservation(0,false),materialObservation(0,false))==MaterialUnits{1,0,0}));
    LHOLO_CHECK((pairedUnits(materialObservation(1,false),materialObservation(1,false))==MaterialUnits{1,1,0}));
    // Native bed head/foot can have different item buckets. Geometry owns
    // the pair and the foot's item identity owns the one material unit.
    for(auto step:{std::array<int,3>{0,0,1},{-1,0,0},{0,0,-1},{1,0,0}}){
        std::array<int,3> reverse{-step[0],-step[1],-step[2]};
        LHOLO_CHECK(materialPairMatches("minecraft:bed","minecraft:bed",step,reverse,false,true,3,7));
        LHOLO_CHECK(materialPairMatches("minecraft:bed","minecraft:bed",reverse,step,true,false,7,3));
        LHOLO_CHECK(!materialPairMatches("minecraft:bed","minecraft:bed",step,reverse,false,false,3,7));
        LHOLO_CHECK(!materialPairMatches("minecraft:bed","minecraft:bed",step,step,false,true,3,7));
        LHOLO_CHECK(!materialPairMatches("minecraft:bed","minecraft:wooden_door",step,reverse,false,true,3,7));
        LHOLO_CHECK(materialPairOwner(5,2,false)==5 && materialPairOwner(2,5,true)==5);
    }
    LHOLO_CHECK(!materialPairMatches("minecraft:bed","minecraft:bed",{},{},false,true,3,7));
    LHOLO_CHECK(materialPairMatches("minecraft:wooden_door","minecraft:wooden_door",{0,1,0},{0,-1,0},false,true,3,3));
    LHOLO_CHECK(!materialPairMatches("minecraft:wooden_door","minecraft:wooden_door",{0,1,0},{0,-1,0},false,true,3,7));
    // Deterministic stress: every edit replaces only one cell's old quantity
    // contribution. Compare each batch against an independent full sum.
    std::vector<std::uint8_t> cells(10000,0);
    MaterialUnits ledger{cells.size()*4,0,cells.size()*4};
    std::uint32_t seed=10427;
    for(int batch=0;batch<100;++batch){
        for(int edit=0;edit<100;++edit){
            seed=1664525u*seed+1013904223u;
            auto const index=seed%cells.size();
            auto const next=materialObservation((seed>>16)%5,false);
            LHOLO_CHECK(subtractUnits(ledger,observedUnits(4,cells[index],false)));
            cells[index]=next;addUnits(ledger,observedUnits(4,next,false));
        }
        MaterialUnits full{};
        for(auto value:cells)addUnits(full,observedUnits(4,value,false));
        LHOLO_CHECK(ledger==full);
    }
    MaterialRequirement stone{.displayName="Stone",.typeName="minecraft:stone",
        .itemId="minecraft:stone",.count=100,.key="item:minecraft:stone",
        .placed=40,.unknown=10,.progressKnown=true};
    MaterialListSnapshot whole;whole.scope={123,0};whole.requirements={stone};whole.available={20};whole.liveProgress=true;
    LHOLO_CHECK(whole.shortage(0)==40);
    LHOLO_CHECK(whole.requirements[0].confirmedRemaining()==50);
    auto budget=computeGrabBudget(whole.requirements,{{"minecraft:stone",20}},true);
    LHOLO_CHECK(budget.at("minecraft:stone")==30);
    MaterialRequirement water{.displayName="Water sources",.typeName="minecraft:water",
        .count=2,.key="minecraft:water",.progressKnown=true,.autoGrab=false,.sourceCells=true};
    MaterialListSnapshot fluids;fluids.requirements={water};fluids.available={std::nullopt};
    LHOLO_CHECK(fluids.shortage(0)==2 && fluids.matches(0,MaterialFilter::Shortage));
    LHOLO_CHECK(summarizeMaterials(fluids).unknownKinds==0);
    LHOLO_CHECK(computeGrabBudget(fluids.requirements,{{"minecraft:water_bucket",1}},true).empty());
    fluids.requirements[0].placed=1;
    LHOLO_CHECK(fluids.shortage(0)==1);
    fluids.requirements[0].placed=2;
    LHOLO_CHECK(fluids.shortage(0)==0 && !fluids.matches(0,MaterialFilter::Shortage));
    auto scaled=lholo::structure::material_rules::scaledMaterialSnapshot(whole,3);
    LHOLO_CHECK(scaled.requirements[0].count==300 && scaled.requirements[0].placed==40);
    LHOLO_CHECK(scaled.shortage(0)==240);
    auto csv=lholo::structure::material_rules::renderJeCsv(whole);
    LHOLO_CHECK(csv.find(",100,50,0,0,10,20,40")!=std::string::npos);
    auto json=lholo::structure::material_rules::renderJeJson(whole);
    LHOLO_CHECK(json.find("\"to_gather\": 40")!=std::string::npos);
    auto other=stone;other.itemAux=2;other.placed=0;other.count=10;other.unknown=0;
    auto variants=computeGrabBudget({stone,other},{{"minecraft:stone",20},{"minecraft:stone|aux=2",4}},true);
    LHOLO_CHECK(variants.at("minecraft:stone")==30 && variants.at("minecraft:stone|aux=2")==6);
    auto& ui=StructureUiState::getInstance();
    ui.clearMaterials();ui.setMaterialHudWhole(false);
    auto token=ui.materialListToken();
    whole.scope.token=token;
    auto visible=whole;visible.visibleScope=true;
    visible.requirements[0].count=25;visible.requirements[0].placed=15;visible.requirements[0].unknown=0;
    auto rev=ui.materialHudRevision();
    LHOLO_CHECK(ui.publishMaterialLedger(whole,visible,token,rev,true,true));
    auto views=ui.materialLedgerViews();
    LHOLO_CHECK(views.first && views.second && views.first->revision==views.second->revision);
    auto h=ui.materialHudView();
    LHOLO_CHECK(h && h->ready && h->requirements[0].remaining()==10);
    LHOLO_CHECK(ui.setMaterialIgnored(whole.scope,stone.key,true));
    LHOLO_CHECK(!ui.materialHudView() && ui.visibleMaterialListView()->isIgnored(0));
    LHOLO_CHECK(!ui.publishMaterialLedger(whole,visible,token,rev,true,true));
    LHOLO_CHECK(ui.publishMaterialLedger(whole,visible,token,ui.materialHudRevision(),true,true));
    LHOLO_CHECK(ui.materialHudView()->requirements.empty());
    LHOLO_CHECK(ui.clearMaterialIgnored(whole.scope));
    ui.setMaterialHudWhole(true);
    LHOLO_CHECK(ui.publishMaterialLedger(whole,visible,token,ui.materialHudRevision(),true,true));
    LHOLO_CHECK(ui.materialHudView()->requirements[0].remaining()==60);
    ui.retireMaterialLedgerProgress();
    LHOLO_CHECK(!ui.materialHudView() && !ui.materialListView()->liveProgress);
    LHOLO_CHECK(ui.materialListView()->requirements[0].unknown==100);
    LHOLO_CHECK(ui.visibleMaterialListView()->requirements.empty());
    ui.clearMaterials();ui.setMaterialHudWhole(false);
}

int runStairShapeComparisonTests();
int runMcstructureInputTests();
int runStructureBlocksCompactTests();
int runCorrectionBulkEventTests();
int main() {
    try {
    // Display helpers such as hotkeyName resolve localized fallbacks, so the
    // production startup step must run before any check exercises them.
    lholo::i18n::initLanguageStore();
    testRedstoneNativeRenderPass();
    testDiodeCurrentShapeIsolation();
    testDiodeVirtualAirNeighborhood();
    testLoadOriginSnapshot();
    LHOLO_CHECK(runProjectionCullingTests()==0);
    LHOLO_CHECK(runProjectionDrawCacheTests()==0);
    LHOLO_CHECK(runOverlayRenderingTests()==0);
    lholo::tests::runSchematicChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runActiveProjectionChecks([](bool ok) { LHOLO_CHECK(ok); });
    testEasyPlaceBurstPolicy();
    testEasyPlaceFloorBandGeometry();
    testEasyPlaceColumnLookup();
    testTransparentQuadSort();
    lholo::tests::runProjectedMeshSortChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runCorrectionBatchPolicyChecks([](bool ok) { LHOLO_CHECK(ok); });
    testLiquidReplayRules();
    testProjectionCoordinateBounds();
    testLoadIntent();
    testStructureTransformConcurrency();
    testRenderCameraRead();
    testProjectionActivationRequests();
    testWorkerTaskBoundary();
    testNativeCallbackBoundary();
    testInitializationTransaction();
    testWorldEventInterest();
    testFutureResult();
    testMaterialHudAvailabilityRevision();
    testMaterialAndVerifierHudConsistency();
    testMaterialDeltaLedger();
    testUnifiedMaterialLedger();
    testMaterialHudPublicationRetirement();
    testMaterialHudImmutableView();
    testCaptureRequestsAndBounds();
    LHOLO_CHECK(runStairShapeComparisonTests() == 0);
    {
        using namespace lholo::structure::capture;
        CaptureChunkGrid grid({{-17,10,-1},{17,11,16}}, {35,2,18});
        LHOLO_CHECK(grid.total() == 12);
        LHOLO_CHECK(captureChunkCoordinate(-17) == -2);
        LHOLO_CHECK(captureChunkCoordinate(-16) == -1);
        LHOLO_CHECK(captureChunkCoordinate(-1) == -1);
        LHOLO_CHECK(captureChunkCoordinate(0) == 0);
        auto const nearChunks = grid.candidatesNear(0,0,8);
        LHOLO_CHECK(nearChunks.size() == grid.total());
        std::vector<unsigned char> seen(35*2*18,0);
        for (auto const& slice : nearChunks) {
            std::array<int,3> offset{slice.min.x + 17,slice.min.y-10,slice.min.z+1};
            auto const n = static_cast<std::size_t>(slice.partSize[0])*slice.partSize[1]*slice.partSize[2];
            for (std::size_t index=0;index<n;++index) {
                auto const dest=captureDestinationIndex(index,slice.partSize,offset,grid.size);
                LHOLO_CHECK(dest<seen.size());
                if(dest<seen.size()) ++seen[dest];
            }
            grid.markCaptured(slice.id);
            grid.markCaptured(slice.id);
        }
        LHOLO_CHECK(grid.complete());
        LHOLO_CHECK(grid.done==grid.total());
        LHOLO_CHECK(grid.candidatesNear(0,0,8).empty());
        LHOLO_CHECK(std::all_of(seen.begin(),seen.end(),[](auto c){return c==1;}));
    }
    {
        using namespace lholo::place;
        PlacementHookState hooks{};
        hooks.tick=hooks.manualStart=hooks.manualUseItem=hooks.manualStop=hooks.manualBuild=true;
        hooks.trapdoorUse=hooks.rotation=hooks.continuation=hooks.update=true;
        LHOLO_CHECK(placementStopReason(PlacementRoute::Easy,hooks)==PlacementStopReason::None);
        LHOLO_CHECK(placementStopReason(PlacementRoute::Manual,hooks)==PlacementStopReason::None);
        LHOLO_CHECK(placementStopReason(PlacementRoute::ProPlace,hooks)==PlacementStopReason::None);
        hooks.rotation=false;
        LHOLO_CHECK(placementStopReason(PlacementRoute::ProPlace,hooks)==PlacementStopReason::RotationHook);
        LHOLO_CHECK(placementStopReason(PlacementRoute::Easy,hooks)==PlacementStopReason::None);
        LHOLO_CHECK(placementStopReason(PlacementRoute::Manual,hooks)==PlacementStopReason::None);
        hooks.trapdoorUse=false;
        LHOLO_CHECK(placementStopReason(PlacementRoute::Easy,hooks)==PlacementStopReason::UseHook);
        hooks.manualStart=false;
        LHOLO_CHECK(placementStopReason(PlacementRoute::Manual,hooks)==PlacementStopReason::ManualHooks);
        LHOLO_CHECK(placementStopReason(PlacementRoute::NativeInventorySwap,hooks,false)==PlacementStopReason::NativeSwap);
        hooks.tick=false;
        LHOLO_CHECK(placementStopReason(PlacementRoute::Range,hooks)==PlacementStopReason::TickHook);
    }
    {
        using namespace lholo::place::detail::native_inventory_swap;
        resetFailed();
        inventorySync.store(41,std::memory_order_release);
        beginExchange(reinterpret_cast<void const*>(0x1234),77,88,41,18,3,2);
        markFailed();
        auto const recorded=failureSnapshot();
        LHOLO_CHECK(recorded.pending && recorded.record.player==reinterpret_cast<void const*>(0x1234));
        LHOLO_CHECK(recorded.record.runtimeId==77 && recorded.record.session==88);
        LHOLO_CHECK(recorded.record.sourceSlot==18 && recorded.record.targetSlot==3 && recorded.record.dimension==2);
        InventoryOwner owner{recorded.record.player,77,88,2};
        auto matches=[](int){return true;};
        LHOLO_CHECK(!reconcileFailed(owner,owner,36,35,matches));
        LHOLO_CHECK(!reconcileFailed(owner,owner,36,36,[](int i){return i!=18;}));
        LHOLO_CHECK(!reconcileFailed(owner,owner,36,36,[](int i){return i!=3;}));
        LHOLO_CHECK(failed.load(std::memory_order_acquire));
        inventorySync.fetch_add(1,std::memory_order_acq_rel);
        for(auto other:{InventoryOwner{&owner,77,88,2},InventoryOwner{owner.player,78,88,2},
            InventoryOwner{owner.player,77,89,2},InventoryOwner{owner.player,77,88,3}}){
            LHOLO_CHECK(!reconcileFailed(owner,other,36,36,matches));
            reconcileFailed(other,other,36,36,matches);
            LHOLO_CHECK(failed.load());
        }
        reconcileFailed(owner,owner,36,36,matches);
        LHOLO_CHECK(!failed.load(std::memory_order_acquire));
        clearExchangeContext();
        markFailed();
        LHOLO_CHECK(!failed.load(std::memory_order_acquire));

        // Every post-swap exit either completes validation or records the
        // exchange as ambiguous. A later unrelated markFailed cannot reuse a
        // stale thread-local identity.
        beginExchange(reinterpret_cast<void const*>(0x2345),78,89,42,19,4,1);
        {
            ExchangeValidation validation;
            validation.arm();
        }
        LHOLO_CHECK(failed.load(std::memory_order_acquire));
        LHOLO_CHECK(!currentExchangeActive);
        LHOLO_CHECK(failureSnapshot().record.runtimeId==78);
        auto const recordedGeneration=failedGeneration.load(std::memory_order_acquire);
        markFailed();
        LHOLO_CHECK(failedGeneration.load(std::memory_order_acquire)==recordedGeneration);
        inventorySync.fetch_add(1,std::memory_order_acq_rel);
        owner={reinterpret_cast<void const*>(0x2345),78,89,1};
        reconcileFailed(owner,owner,36,36,matches);
        LHOLO_CHECK(!failed.load(std::memory_order_acquire));

        beginExchange(reinterpret_cast<void const*>(0x3456),79,90,43,20,5,0);
        {
            ExchangeValidation validation;
            validation.arm();
            validation.complete();
        }
        LHOLO_CHECK(!currentExchangeActive);
        markFailed();
        LHOLO_CHECK(!failed.load(std::memory_order_acquire));

        // A dimension/world reset may reenter before the caller validates the
        // native after-image. Preserve that exchange identity across the reset
        // so the ambiguous result is recorded against the old generation.
        inventorySync.store(50,std::memory_order_release);
        beginExchange(reinterpret_cast<void const*>(0x4567),80,91,50,21,6,0);
        inventorySync.fetch_add(1,std::memory_order_acq_rel);
        resetFailed(/*preserveCurrentExchange=*/true);
        LHOLO_CHECK(currentExchangeActive);
        LHOLO_CHECK(!failed.load(std::memory_order_acquire));
        {
            ExchangeValidation validation;
            validation.arm();
        }
        auto const resetFailure=failureSnapshot();
        LHOLO_CHECK(resetFailure.pending && resetFailure.record.runtimeId==80);
        LHOLO_CHECK(resetFailure.record.generation==50 && !currentExchangeActive);
        reconcileFailed(owner,owner,36,36,matches);
        LHOLO_CHECK(failed.load());
        resetFailed();
        LHOLO_CHECK(!failed.load(std::memory_order_acquire));
        resetFailed();
    }
    testEpochFailure();
    testImGuiFrameRecovery();
    testSingleTaskWorker();
    testPersistentResultWorker();
    testSectionBlockSnapshot();
    lholo::tests::runSectionSnapshotChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runSectionBlockTransformCacheChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runLocalCorrectionPriorityGridChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runOpaqueOutlineEdgeGridChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runCorrectionFaceMaskChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runCorrectionFillRunChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runPresentFrameStatsChecks([](bool ok) { LHOLO_CHECK(ok); });
    testMeshDiagnosticGate();
    lholo::tests::runCompanionCallbackChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runComparisonStyleChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runVerifierHighlightChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runProjectedPistonChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runManualPlacementChecks([](bool ok) { LHOLO_CHECK(ok); });
lholo::tests::runProjectionPickBlockChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runProjectionEditChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runProjectionEditDraftChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runEasyPlaceTelemetryChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runWorldEditChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runManualVerificationChecks([](bool ok) { LHOLO_CHECK(ok); });
    lholo::tests::runDirectMenuChecks([](bool ok) { LHOLO_CHECK(ok); });
    testNativeLiquidUvRemap();
    testPraxisCompatLiquidColor();
    testGlassLiquidFaceOrder();
    testNativeLiquidInternalFaceCull();
    testLayoutRules();
    testProgress();
    testSharedPlacementOrigin();
    testBundledDefaultConfig();
    testSettingsStore();
    testComparisonSettings();
    testSettingsCurrentKeyPriority();
    testAtomicOutput();
    testStructureSession();
    testPlacementState();
    testStructureUiState();
    testHotkeyFormat();
    testViewMoveBasis();
    testHookLifecycle();
    testBlockPlacementRules();
    testJavaTextComponents();
    testI18n();
    LHOLO_CHECK(runMcstructureInputTests() == 0);
    LHOLO_CHECK(runStructureBlocksCompactTests() == 0);
    LHOLO_CHECK(runCorrectionBulkEventTests() == 0);
    lholo::tests::runHudControlChecks([](bool ok) { LHOLO_CHECK(ok); });
    std::printf("LHoloLogicTests: %d checks, %d failures\n", gChecks, gFailures);
    return gFailures == 0 ? 0 : 1;
    } catch (std::exception const& exception) {
        std::fprintf(stderr, "LHoloLogicTests unhandled test error after %d checks: %s\n", gChecks, exception.what());
        return 1;
    }
}
