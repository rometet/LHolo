#include "render/RenderCameraPosition.h"
// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Projection frame orchestration: structure activation, world-context check,
// opaque/transparent mesh submission, hit-select suppression and the
// post-block-entity frame entry. Session state is accessed through the
// ProjectionSession contract.

#include "projection/runtime/ProjectionRenderFrame.h"
#include "resourcepacks/WorldPackReloadState.h"
#include "projection/runtime/ProjectionSession.h"

#include "projection/core/ProjectionInternalTypes.h"
#include "projection/core/ProjectionLiquidCompatColor.h"
#include "projection/core/ProjectionRules.h"
#include "projection/core/ProjectionCoordinateBounds.h"
#include "projection/core/ProjectionState.h"
#include "projection/core/ProjectionRegionBoundsPolicy.h"
#include "render/BoxWireframeMask.h"
#include "render/OverlayColorEncoding.h"
#include "projection/mesh/ProjectionMeshWorker.h"
#include "projection/mesh/ProjectionRenderer.h"
#include "projection/mesh/ProjectionSectionBuilder.h"
#include "projection/runtime/ProjectionFramePipeline.h"
#include "projection/runtime/ProjectionFrameTiming.h"
#include "projection/runtime/ProjectionVisibility.h"
#include "projection/runtime/ProjectionInvalidation.h"
#include "projection/runtime/ProjectionLifecycle.h"
#include "projection/runtime/ProjectionLiveAnchor.h"
#include "projection/runtime/ProjectionRegionMeshReuse.h"
#include "projection/runtime/ProjectionProgress.h"
#include "projection/runtime/ProjectionWorldEvents.h"
#include "projection/runtime/VerifierHighlightRules.h"
#include "projection/world/ProjectionPlacement.h"

#include "app/ScopeExit.h"

#include "overlay/BoundsWireframe.h"
#include "place/PlaceHelper.h"
#include "plugin/LHolo.h"
#include "structure/capture/StructureCapture.h"
#include "structure/StructureLoader.h"
#include "structure/StructureSession.h"
#include "structure/SchematicRuntime.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <Windows.h>
#include <exception>
#include <memory>
#include <tuple>
#include <utility>

#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/game/ItemInHandRenderer.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/levelgen/structure/LegacyStructureSettings.h"

#include "ll/api/mod/NativeMod.h"

namespace lholo::projection::detail {
namespace {

std::optional<Vec3> renderCameraPosition(BaseActorRenderContext const& renderContext) {
    auto const camera = render::readRenderCameraPosition(renderContext);
    if (!camera) return std::nullopt;
    return Vec3{camera->x, camera->y, camera->z};
}

void resetWorldAfterExit() {
    place::resetWorldSession();
    structure::capture::clear();
    structure::resetWorldSession();
    place::restoreDesiredPlacementMode();
    structure::showActionHint(
        i18n::Message{i18n::TextKey::ActionHintWorldExited},
        structure::kProjectionLifecycleHintDurationMs
    );
}

auto& logger() {
    return LHolo::getInstance().getSelf().getLogger();
}

void recordGlassR3CameraSample(
    ProjectionState& state,
    std::optional<Vec3> const& camera
) noexcept {
    ++state.glassR3RenderCallbacks;
    if (!camera) {
        ++state.glassR3InvalidCameraCallbacks;
        return;
    }
    if (state.glassR3LastCamera) {
        auto const dx = std::fabs(camera->x - state.glassR3LastCamera->x);
        auto const dy = std::fabs(camera->y - state.glassR3LastCamera->y);
        auto const dz = std::fabs(camera->z - state.glassR3LastCamera->z);
        auto const delta = (std::max)(dx, (std::max)(dy, dz));
        if (delta > 0.00001F) {
            ++state.glassR3CameraChangedSamples;
            if (delta <= 0.01F) ++state.glassR3CameraJitterSamples;
        }
    }
    state.glassR3LastCamera = *camera;
}

void maybeLogGlassR3(
    ProjectionState& state,
    bool cameraValid,
    Vec3 const* camera
) noexcept {
    auto const now = static_cast<std::uint64_t>(GetTickCount64());
    if (state.glassR3LastDiagnosticMs != 0
        && now - state.glassR3LastDiagnosticMs < 4000) return;
    state.glassR3LastDiagnosticMs = now;
    auto const cameraX = camera ? camera->x : 0.0F;
    auto const cameraY = camera ? camera->y : 0.0F;
    auto const cameraZ = camera ? camera->z : 0.0F;
    logger().info(
        "LHoloGlassR3 cameraValid={} camera=({},{},{}) callbacks={} invalidCamera={} "
        "cameraChanged={} cameraJitter={} retainedDrawCalls={} blendDrawCalls={} "
        "revisionChurn={} unsupportedLayouts={} sortInvalid={} sortChanged={}",
        cameraValid ? 1 : 0,
        cameraX,
        cameraY,
        cameraZ,
        state.glassR3RenderCallbacks,
        state.glassR3InvalidCameraCallbacks,
        state.glassR3CameraChangedSamples,
        state.glassR3CameraJitterSamples,
        state.glassR3RetainedDrawCalls,
        state.glassR3BlendDrawCalls,
        state.glassR3RevisionChurn,
        state.glassR3UnsupportedLayoutObservations,
        state.glassR3SortInvalid,
        state.glassR3SortChanged
    );
    state.glassR3RenderCallbacks = 0;
    state.glassR3InvalidCameraCallbacks = 0;
    state.glassR3CameraChangedSamples = 0;
    state.glassR3CameraJitterSamples = 0;
    state.glassR3RetainedDrawCalls = 0;
    state.glassR3BlendDrawCalls = 0;
    state.glassR3RevisionChurn = 0;
    state.glassR3UnsupportedLayoutObservations = 0;
    state.glassR3SortInvalid = 0;
    state.glassR3SortChanged = 0;
}

bool enableStructureProjection(
    ProjectionState& state,
    BaseActorRenderContext& renderContext,
    std::shared_ptr<structure::LoadedStructure const> loaded
) {
    ProjectionState next;
    if (!prepareProjectionState(next, renderContext, std::move(loaded))) return false;
    auto& client = renderContext.mClientInstance;
    auto* player = client.getLocalPlayer();
    // prepareProjectionState() checked the player earlier, but world/dimension
    // transitions may invalidate it before this function continues.
    if (!player) return false;
    if (auto const anchor = ProjectionSession::getInstance().consumeAnchor()) {
        next.anchor = BlockPos{anchor->x, anchor->y, anchor->z};
    } else {
        auto const& position = player->getPosition();
        // Player position is the feet/air cell. Default a newly loaded
        // structure to the supporting ground cell directly below it.
        auto const cell = checkedBlockCell({position.x, position.y, position.z}, 1);
        if (!cell) {
            logger().error("Projection activation rejected an invalid player position");
            structure::showActionHint(i18n::Message{i18n::TextKey::StatusCoordinatesInvalid});
            return false;
        }
        next.anchor = BlockPos{(*cell)[0], (*cell)[1] - 1, (*cell)[2]};
    }
    state = std::move(next);
    state.enabled = true;
    try {
        if (meshWorkerIsDisabledForSession()) {
            state.asyncMeshBuildingEnabled = false;
        } else {
            state.meshWorkerGeneration = startMeshWorker();
        }
    } catch (std::exception const& exception) {
        state.asyncMeshBuildingEnabled = false;
        disableMeshWorkerForSession();
        logger().warn("Projection mesh worker initialization failed; using synchronous fallback: {}", exception.what());
    } catch (...) {
        state.asyncMeshBuildingEnabled = false;
        disableMeshWorkerForSession();
        logger().warn("Projection mesh worker initialization failed; using synchronous fallback");
    }
    auto const transform = structure::detail::StructureSession::getInstance().transform();
    if (auto const origin = checkedProjectionOrigin({state.anchor.x, state.anchor.y, state.anchor.z},
            {transform.offsetX, transform.offsetY, transform.offsetZ},
            {state.structure->sizeX, state.structure->sizeY, state.structure->sizeZ}, transform.rotation)) {
        publishProjectionWorldEventInterest(makeProjectionWorldEventInterest(
            *state.structure, *origin, transform.mirror, transform.rotation
        ));
    } else {
        publishProjectionWorldEventInterest(WorldEventInterest{});
    }
    attachProjectionWorldEvents(player->getLevel(), player->getDimensionBlockSource());
    initializePublishedBuildProgress(state.structure->renderBlocks.size());
    if(!structure::recordProjectionAnchor(state.structure,state.structureGeneration,state.anchor.x,state.anchor.y,state.anchor.z))return false;
    // Publish the anchor only after the activation and its anchor recording
    // succeeded, so a projection edit can prove the anchor belongs to exactly
    // the generation it is about to republish.
    liveAnchorPublication().publish(LiveProjectionAnchor{
        state.anchor.x, state.anchor.y, state.anchor.z, state.structureGeneration});
    logger().info(
        "Structure projection enabled: {} renderable blocks at ({}, {}, {})",
        state.structure->renderBlocks.size(),
        state.anchor.x,
        state.anchor.y,
        state.anchor.z
    );
    return true;
}

void suspendProjectionDimension(ProjectionState& state) {
    auto const anchor = state.anchor;
    place::resetDimensionSession();
    structure::resetDimensionSession();
    ProjectionSession::getInstance().suspendForDimension(
        state.structureGeneration,
        state.dimensionId,
        ProjectionAnchor{anchor.x, anchor.y, anchor.z}
    );
    suspendProjectionState(state);
    structure::showActionHint(
        i18n::Message{i18n::TextKey::ActionHintProjectionSuspended},
        structure::kProjectionLifecycleHintDurationMs
    );
}

void renderProjection(
    ProjectionState&          state,
    BaseActorRenderContext&   renderContext,
    bool                      renderAlphaLayer
) {
    auto& client = renderContext.mClientInstance;
    auto* player  = client.getLocalPlayer();

    // The render callback can race a world/dimension transition. Never
    // dereference a player or immutable projection maps after they disappear.
    if (!player || !state.structure || !state.blockTessellator
        || !state.worldLookup || !state.expectedWorldBlockActors) {
        return;
    }

    auto& tessellator = renderContext.mScreenContext.tessellator;
    auto const cameraPosition = renderCameraPosition(renderContext);
    recordGlassR3CameraSample(state, cameraPosition);
    if (!cameraPosition) {
        // An invalid/temporarily unreadable native context must not turn into
        // the origin. The origin is a valid projection coordinate and would
        // make both the world matrix and transparent sort appear plausible
        // while using the wrong camera for this callback.
        maybeLogGlassR3(state, false, nullptr);
        return;
    }
    Vec3 const camera = *cameraPosition;
    app::ScopeExit glassR3Log([&]() noexcept {
        maybeLogGlassR3(state, true, &camera);
    });
    if (!renderAlphaLayer) {
        auto const transform = structure::detail::StructureSession::getInstance().transform();
        auto const mirrorMode = transform.mirror;
        auto const rotationTurns = transform.rotation;
        auto const mirror = getProjectionMirror(mirrorMode);
        auto const rotation = getProjectionRotation(rotationTurns);
        LegacyStructureSettings transformSettings{
            mirror,
            rotation,
            nullptr,
            BoundingBox{}
        };
        bool const identityTransform = mirrorMode == 0 && rotationTurns == 0;
        auto const offsetX = transform.offsetX;
        auto const offsetY = transform.offsetY;
        auto const offsetZ = transform.offsetZ;
        auto const layerDisplayMode = transform.layerDisplayMode;
        auto const layerAxis = transform.layerAxis;
        auto const origin = checkedProjectionOrigin(
            {state.anchor.x, state.anchor.y, state.anchor.z},
            {offsetX, offsetY, offsetZ},
            {state.structure->sizeX, state.structure->sizeY, state.structure->sizeZ}, rotationTurns
        );
        if (!origin) {
            if (!state.placementCoordinatesInvalid) {
                logger().error("Projection origin/extent exceeds the int-coordinate domain; adjust its offset");
                structure::showActionHint(i18n::Message{i18n::TextKey::StatusCoordinatesInvalid});
            }
            state.placementCoordinatesInvalid = true;
            return;
        }
        state.placementCoordinatesInvalid = false;
        auto const maxLayer = layerAxis == structure::LayerAxis::Material
            ? std::max(0, static_cast<int>(state.structure->materialCount) - 1)
            : std::max(
                0,
                (layerAxis == structure::LayerAxis::X ? state.structure->sizeX : structure::layerCount(structure::PlacementTransform{{state.structure->sizeX,state.structure->sizeY,state.structure->sizeZ},{},rotationTurns,mirrorMode}.placedSize(), layerAxis)) - 1
            );
        auto const displayLayer = std::clamp(
            transform.displayLayer, 0, maxLayer
        );
        auto& session = ProjectionSession::getInstance();
        auto const structureOpacity = session.opacity();
        auto const correctionFillOpacity = session.correctionFillOpacity();
        auto const correctionOutlineOpacity = session.correctionOutlineOpacity();
        auto const comparisonStrength = session.comparisonStrength();
        auto const correctionOutlineWidth = session.correctionOutlineWidth();
        auto const layerUpdateStarted = std::chrono::steady_clock::now();
        auto const invalidation = reconcileProjectionInvalidation(
            state,
            ProjectionInvalidationSettings{
                .mirrorMode               = mirrorMode,
                .rotationTurns            = rotationTurns,
                .offsetX                  = offsetX,
                .offsetY                  = offsetY,
                .offsetZ                  = offsetZ,
                .layerDisplayMode         = layerDisplayMode,
                .displayLayer             = displayLayer,
                .layerAxis                = layerAxis,
                .structureOpacity         = structureOpacity,
                .correctionFillOpacity    = correctionFillOpacity,
                .correctionOutlineOpacity = correctionOutlineOpacity,
                .comparisonStrength       = comparisonStrength,
                .correctionOutlineWidth   = correctionOutlineWidth
            }
        );
        // A layer-only change uses an immutable lightweight lookup view, not a
        // new 1M-cell placement/actor/initial-correction rebuild. Full rebuilds
        // remain mandatory for pose changes or incomplete placement.
        if (invalidation.layerOnlyChanged() && !state.placementBuildActive) {
            if (!refreshProjectionLayerView(
                    state, player->getDimensionBlockSource(),
                    layerAxis, layerDisplayMode, displayLayer)) {
                state.cachedRotation = -1; // retry through full placement next frame
                return;
            }
            auto const elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - layerUpdateStarted).count();
            auto const staleSections = std::count_if(state.sections.begin(), state.sections.end(),
                [](SectionState const& section) { return section.layerStale; });
            logger().info("Projection layer fast switch: axis={} mode={} layer={} setupUs={} staleSections={}/{}",
                static_cast<int>(layerAxis), static_cast<int>(layerDisplayMode), displayLayer,
                elapsedUs, staleSections, state.sections.size());
        } else if (invalidation.placementViewChanged() || state.placementBuildActive) {
            auto const placementReady = rebuildProjectionPlacement(
                state,
                player->getDimensionBlockSource(),
                renderContext.mBlockEntityRenderDispatcher,
                transformSettings,
                ProjectionPlacementSettings{
                    .mirrorMode        = mirrorMode,
                    .rotationTurns     = rotationTurns,
                    .offsetX           = offsetX,
                    .offsetY           = offsetY,
                    .offsetZ           = offsetZ,
                    .layerDisplayMode  = layerDisplayMode,
                    .displayLayer      = displayLayer,
                    .layerAxis         = layerAxis,
                    .identityTransform = identityTransform
                },
                invalidation.placementViewChanged()
            );
            if (!placementReady) return;
        }
        ProjectionSectionBuildSettings const sectionBuildSettings{
            .mirror                   = mirror,
            .rotation                 = rotation,
            .mirrorMode               = mirrorMode,
            .rotationTurns            = rotationTurns,
            .offsetX                  = offsetX,
            .offsetY                  = offsetY,
            .offsetZ                  = offsetZ,
            .structureOpacity         = structureOpacity,
            .correctionFillOpacity    = correctionFillOpacity,
            .correctionOutlineOpacity = correctionOutlineOpacity,
            .comparisonStrength       = comparisonStrength,
            .correctionOutlineWidth   = correctionOutlineWidth,
            .identityTransform        = identityTransform
        };
        // A region-only activation can reuse uploaded meshes from unchanged
        // source sections; do so after the virtual world is ready but before
        // correction scanning and section scheduling.
        if(state.pendingRegionReuse){
            auto const reused=restoreUnchangedRegionMeshes(state);
            logger().info("Region activation GPU mesh reuse: {} / {} sections",
                reused,state.sections.size());
        }
        // Recalculate view classification before choosing CPU mesh work.
        updateProjectionVisibility(state,renderContext,camera);
        processProjectionOpaqueFrame(
            state,
            tessellator,
            player->getDimensionBlockSource(),
            camera,
            transformSettings,
            sectionBuildSettings,
            layerDisplayMode,
            displayLayer,
            layerAxis
        );
    }

    // The alpha callback can arrive while the opaque callback is still
    // incrementally constructing the initial placement snapshot. Do not render
    // or schedule against a partial virtual world.
    if (state.placementBuildActive || state.placementCoordinatesInvalid) return;
    // Keep the authoritative update/worker pipeline converging while hidden;
    // visibility gates submission, without retaining a backlog of world facts.
    if (!structure::detail::StructureSession::getInstance().visible()) return;

    // Keep vanilla world queries at their real BlockPos, but do not upload large
    // absolute coordinates to the GPU. Render vertices relative to the projection
    // origin, matching the strategy used by chunk meshes.
    BlockPos const renderOrigin{
        state.anchor.x + state.cachedOffsetX,
        state.anchor.y + state.cachedOffsetY,
        state.anchor.z + state.cachedOffsetZ
    };
    auto const structureOpacity = ProjectionSession::getInstance().opacity();

    submitProjectedBlockActorPass(
        state,
        renderContext,
        player->getDimensionBlockSource(),
        camera,
        structureOpacity,
        renderAlphaLayer
    );

    auto matrix = renderContext.mScreenContext.camera.worldMatrixStack.get().push(false);
    matrix.mat->translate(
        static_cast<float>(renderOrigin.x) - camera.x,
        static_cast<float>(renderOrigin.y) - camera.y,
        static_cast<float>(renderOrigin.z) - camera.z
    );

    auto& itemRenderer = renderContext.mItemInHandRenderer;
    auto const& blendMaterial = itemRenderer.mMatBlendBlock.get();
    if (blendMaterial.mRenderMaterialInfoPtr.get() == nullptr) return;

    if (!state.terrainTextureVariant) {
        logger().error("Projection terrain texture is not available");
        return;
    }

    if (state.meshDiagnosticGate.inspect(!state.meshPreflightDone, GetTickCount64())) {
        auto const countValid = [](auto const& meshes) {
            return std::count_if(meshes.begin(), meshes.end(), [](auto const& mesh) {
                return mesh && mesh->isValid();
            });
        };
        std::size_t normalMeshes{};
        for (auto const& sectionState : state.sections) {
            for (auto const& mesh : sectionState.meshes) {
                if (mesh && mesh->isValid()) ++normalMeshes;
            }
        }
        auto const warningMeshes = countValid(state.warningFillSectionMeshes);
        auto const outlineMeshes = countValid(state.correctionOutlineSectionMeshes);
        auto const wrongFillMeshes = countValid(state.wrongFillSectionMeshes);
        auto const wrongOutlineMeshes = countValid(state.wrongOutlineSectionMeshes);
        auto const nativeLiquidMeshes = countValid(state.nativeLiquidSectionMeshes);
        auto const praxisCompatLiquidSections = std::count_if(
            state.praxisCompatLiquidSections.begin(),
            state.praxisCompatLiquidSections.end(),
            [](auto const& data) { return data && data->ready(); }
        );
        auto const liquidMeshes = countValid(state.liquidProxySectionMeshes);
        auto const placeholderMeshes = countValid(state.blockEntityPlaceholderSectionMeshes);
        if (normalMeshes + warningMeshes + outlineMeshes + wrongFillMeshes
            + wrongOutlineMeshes + nativeLiquidMeshes + praxisCompatLiquidSections
            + liquidMeshes + placeholderMeshes != 0) {
            state.meshPreflightDone = true;
            auto const& telemetry = state.nativeLiquidTelemetry;
            logger().info(
                "PHASE3C_NATIVE_LIQUID_TELEMETRY attempted={} positive={} zero={} failure={} vertices={} uv0={} uvAtlasResolvedCells={} uvRemappedVertices={} uvRemapFailures={} verticesBeforeCull={} verticesCulled={} verticesAfterCull={} facePairsCulled={} cullSkipped={} colors={} alphaModified={} virtualLiquidHits={} signTextResolved={} signTextDraws={} terrainBlendResolved={} terrainBlendDraws={} legacyMaterialDraws={} proxyFallbackCells={} proxyDrawCells={} nativeMeshes={} proxyMeshes={}",
                telemetry.nativeLiquidCellsAttempted,
                telemetry.nativeLiquidTessellationPositive,
                telemetry.nativeLiquidTessellationZero,
                telemetry.nativeLiquidTessellationFailure,
                telemetry.nativeLiquidVertices,
                telemetry.nativeLiquidUvVertices,
                telemetry.nativeLiquidUvAtlasResolvedCells,
                telemetry.nativeLiquidUvRemappedVertices,
                telemetry.nativeLiquidUvRemapFailures,
                telemetry.nativeLiquidVerticesBeforeCull,
                telemetry.nativeLiquidVerticesCulled,
                telemetry.nativeLiquidVerticesAfterCull,
                telemetry.nativeLiquidFacePairsCulled,
                telemetry.nativeLiquidCullSkipped,
                telemetry.nativeLiquidColorVertices,
                telemetry.nativeLiquidAlphaModifiedVertices,
                telemetry.virtualLiquidQueryHits,
                telemetry.nativeLiquidSignTextResolved,
                telemetry.nativeLiquidSignTextDraws,
                telemetry.nativeLiquidTerrainBlendResolved,
                telemetry.nativeLiquidTerrainBlendDraws,
                telemetry.nativeLiquidLegacyMaterialDraws,
                telemetry.liquidProxyFallbackCells,
                telemetry.liquidProxyDrawCells,
                nativeLiquidMeshes,
                liquidMeshes
            );
            logger().info(
                "PRAXIS_EXACT_REPLAY_TELEMETRY path={} attempted={} positive={} zero={} failure={} vertices={} uvRemapped={} uvFailures={} beforeCull={} culled={} afterCull={} facePairs={} cullSkipped={} derivedColors={} waterSeedVertices={} lavaNativeVertices={} buildSections={} positions={} normals={} tangents={} colors={} boneIds={} uv0={} uv1={} uv2={} pbr={} mers={} geoType={} quadInfo={} fullNativeStreamsPreserved={} textureRefSubmit={} terrainTextureBound={} perVertexReemit={} doubleLiquidBuild={} shaderColorWhite={} signTextResolved={} terrainTextureReady={} immediateSubmits={} submitPerFrame={} verticesReplayedPerFrame={} replayMicros={} submitMicros={} aggregateBuilds={} retainedFallbackDraws={} compatSections={}",
                ActiveNativeLiquidRenderPath == NativeLiquidRenderPath::PraxisCompat
                    ? "PraxisExactReplay" : "LHoloRetained",
                telemetry.praxisCompatCellsAttempted,
                telemetry.praxisCompatTessellationPositive,
                telemetry.praxisCompatTessellationZero,
                telemetry.praxisCompatTessellationFailure,
                telemetry.praxisCompatVertices,
                telemetry.praxisCompatUvRemappedVertices,
                telemetry.praxisCompatUvRemapFailures,
                telemetry.praxisCompatVerticesBeforeCull,
                telemetry.praxisCompatVerticesCulled,
                telemetry.praxisCompatVerticesAfterCull,
                telemetry.praxisCompatFacePairsCulled,
                telemetry.praxisCompatCullSkipped,
                telemetry.praxisCompatDerivedColorVertices,
                telemetry.praxisCompatWaterSeedVertices,
                telemetry.praxisCompatLavaNativeVertices,
                telemetry.praxisCompatBuildSections,
                telemetry.praxisCompatCapturedPositions,
                telemetry.praxisCompatCapturedNormals,
                telemetry.praxisCompatCapturedTangents,
                telemetry.praxisCompatCapturedColors,
                telemetry.praxisCompatCapturedBoneIds,
                telemetry.praxisCompatCapturedUv0,
                telemetry.praxisCompatCapturedUv1,
                telemetry.praxisCompatCapturedUv2,
                telemetry.praxisCompatCapturedPbrTextureIndices,
                telemetry.praxisCompatCapturedMers,
                telemetry.praxisCompatCapturedGeoType,
                telemetry.praxisCompatCapturedQuadInfo,
                telemetry.praxisCompatFullNativeStreamsPreserved,
                telemetry.praxisCompatTextureRefSubmit,
                telemetry.praxisCompatTerrainTextureBound,
                telemetry.praxisCompatPerVertexReemit,
                telemetry.praxisCompatDoubleLiquidBuildSections,
                telemetry.praxisCompatShaderColorWhite,
                telemetry.praxisCompatSignTextResolved,
                telemetry.praxisCompatTerrainTextureReady,
                telemetry.praxisCompatImmediateSubmits,
                telemetry.praxisCompatImmediateSubmitsPerFrame,
                telemetry.praxisCompatVerticesReplayedPerFrame,
                telemetry.praxisCompatReplayMicros,
                telemetry.praxisCompatSubmitMicros,
                telemetry.praxisCompatAggregateBuilds,
                telemetry.praxisCompatRetainedFallbackDraws,
                praxisCompatLiquidSections
            );
            logger().info(
                "PRAXIS_LIQUID_EFFECTIVE_ALPHA waterAlpha={} lavaAlpha={} waterSeedVertices={} lavaNativeVertices={}",
                PraxisWaterDerivedAlpha,
                PraxisLavaDerivedAlpha,
                telemetry.praxisCompatWaterSeedVertices,
                telemetry.praxisCompatLavaNativeVertices
            );
            logger().info(
                "PRAXIS_SUBMERGED_BODY_TELEMETRY compositeCells={} positive={} zero={} vertices={}",
                telemetry.compositeBodyLiquidCells,
                telemetry.compositeBodyTessellationPositive,
                telemetry.compositeBodyTessellationZero,
                telemetry.compositeBodyVertices
            );
        }
    }

    try {
        submitProjectionMeshPass(
            state,
            renderContext,
            client,
            renderOrigin,
            camera,
            structureOpacity,
            renderAlphaLayer,
            ProjectionSession::getInstance().structureBoundsEnabled(),
            ProjectionSession::getInstance().correctionSeeThrough(),
            ProjectionSession::getInstance().missingSeeThrough()
        );
    } catch (std::exception const& exception) {
        logger().error("Projection immediate mesh submission failed: {}", exception.what());
        resetProjectionState(state);
        return;
    } catch (...) {
        logger().error("Projection immediate mesh submission failed with an unknown exception");
        resetProjectionState(state);
        return;
    }
}

} // namespace

bool shouldSuppressProjectionHitSelect(BlockPos const& pos) {
    if (projectionWorldEventsFailed()) return false;
    if (!structure::detail::StructureSession::getInstance().visible()) return false;
    return ProjectionSession::getInstance().withLockedState(
        [&](ProjectionState& state, overlay::BoundsWireframe&) {
            if (state.enabled && state.structure && !state.placementCoordinatesInvalid && !state.placementBuildActive) {
                auto const found = state.worldLookup->indexAt(
                    std::tuple{pos.x, pos.y, pos.z}
                );
                if (found && *found < state.correctionStates.size()) {
                    auto const correctionState = state.correctionStates.get(*found);
                    if (correctionState == CorrectionState::WrongType
                        || correctionState == CorrectionState::WrongState) {
                        // LHolo already renders a complete red/yellow hull and
                        // outline for this cell. Vanilla's coincident hit-select
                        // overlay adds a second surface only while the crosshair
                        // targets it, producing the observed flicker.
                        return true;
                    }
                }
                auto const x = static_cast<std::int64_t>(pos.x) - state.anchor.x - state.cachedOffsetX;
                auto const y = static_cast<std::int64_t>(pos.y) - state.anchor.y - state.cachedOffsetY;
                auto const z = static_cast<std::int64_t>(pos.z) - state.anchor.z - state.cachedOffsetZ;
                auto const sizeX = state.cachedRotation & 1 ? state.structure->sizeZ : state.structure->sizeX;
                auto const sizeZ = state.cachedRotation & 1 ? state.structure->sizeX : state.structure->sizeZ;
                if (x < 0 || x >= sizeX || y < 0 || y >= state.structure->sizeY || z < 0 || z >= sizeZ) return false;
                BlockPos const transformed{static_cast<int>(x), static_cast<int>(y), static_cast<int>(z)};
                auto const local = inverseTransformStructurePosition(
                    transformed,
                    *state.structure,
                    state.cachedMirror,
                    state.cachedRotation
                );
                if (state.extraBlockPositions.contains(
                        std::tuple{local.x, local.y, local.z}
                    )) {
                    // Extra cells use the same correction material as the
                    // red/yellow markers, so the vanilla coincident selection
                    // overlay must be suppressed for the same reason.
                    return true;
                }
            }
            return false;
        }
    );
}

void renderProjectionFrame(BaseActorRenderContext& renderContext, bool renderAlphaLayer) {
    auto const beginFrame = std::chrono::steady_clock::now();
    bool hadActiveProjection = false;
    app::ScopeExit sampleHookCpu([&]() noexcept {
        if (!hadActiveProjection) return;
        auto const elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - beginFrame).count();
        if (elapsed >= 0) projectionFrameTiming().record(renderAlphaLayer,
            static_cast<std::uint64_t>(elapsed));
    });
    auto& reload=resourcepacks::state();
    // Observe physical owner identities even when admission is closed. Query
    // itself never invokes these normal-engine-owner getters.
    {
        std::lock_guard lifecycleLock(projectionWorldLifecycleMutex());
        bool const destroyed=consumeWorldExitRequest() || projectionDimensionSourceDestroyed();
        if(destroyed) {
            if(reload.snapshot()->closed){reload.invalidate();return;}
            // The open path below performs existing world/dimension cleanup.
            // Do not dereference the old player/Level before that cleanup.
        } else {
            auto& observedClient=renderContext.mClientInstance;
            auto* observedPlayer=observedClient.getLocalPlayer();
            auto* observedRenderer=observedClient.getLevelRenderer();
            if(observedPlayer && observedRenderer) {
                resourcepacks::Owner const physicalOwner{
                    reinterpret_cast<std::uintptr_t>(&observedPlayer->getLevel()),reinterpret_cast<std::uintptr_t>(&observedClient),
                    reinterpret_cast<std::uintptr_t>(observedRenderer),reinterpret_cast<std::uintptr_t>(&observedPlayer->getDimension())};
                reload.observe(physicalOwner);
                // Register normal engine-service lifetime before bounds/mesh
                // submission. This is not a private GPU completion receipt.
                reload.nativeResourcesObserved(physicalOwner);
            }
            else if(reload.snapshot()->closed){reload.invalidate();return;}
        }
    }
    auto checkpoint=reload.snapshot();
    if(checkpoint->closed) {
        if(checkpoint->reply.phase!=resourcepacks::WorldPackReloadPhase::Reacquiring || checkpoint->ready[0])return;
        auto lease=reload.enter(resourcepacks::Role::Projection,true);if(!lease)return;
        ProjectionSession::getInstance().withLockedState([&](ProjectionState& state,overlay::BoundsWireframe& captureBounds) {
            std::lock_guard lifecycleLock(projectionWorldLifecycleMutex());
            auto current=reload.ownerCallbackSnapshot(lease,*checkpoint,resourcepacks::WorldPackReloadPhase::Reacquiring,
                consumeWorldExitRequest(),projectionDimensionSourceDestroyed());
            if(!current || current->ready[0])return;
            // Intent survives an unsuccessful reacquisition and a later rollback.
            static bool wanted{};
            static std::shared_ptr<structure::LoadedStructure const> source;
            static BlockPos anchor;
            if(!current->retired[0]) {
                if(state.enabled){wanted=true;source=state.structure;anchor=state.anchor;}
                resetProjectionState(state);captureBounds.clear();
                reload.retiredOwner(resourcepacks::Domain::Projection,current->serial);
                reload.gpuReceipt(resourcepacks::Domain::Projection,current->serial,resourcepacks::OwnedGpuFence::NoOwnedSubmission);
            }
            bool rebuilt=!wanted;
            if(wanted) {
                // Reacquire atlas/tessellator/UVs through this normal render
                // owner after the game's reload has settled. CPU recreation
                // submits no frame and does not manufacture a GPU receipt.
                ProjectionSession::getInstance().requestAnchor(anchor.x,anchor.y,anchor.z);
                rebuilt=enableStructureProjection(state,renderContext,source);
                if(rebuilt){wanted=false;source.reset();}
            }
            reload.rebuilt(resourcepacks::Domain::Projection,current->serial,rebuilt);
        });
        return;
    }
    auto lease=reload.enter(resourcepacks::Role::Projection);if(!lease)return;
    if(reload.snapshot()->closed)return;
    bool clearStructure = false;
    bool worldExitPending = consumeWorldExitRequest();
    if (worldExitPending) {
        resetWorldAfterExit();
        return;
    }
    ProjectionSession::getInstance().withLockedState(
        [&](ProjectionState& state, overlay::BoundsWireframe& captureBounds) {
            // The Level listener already joins mesh workers before destruction.
            // In-progress render calls need the same lifetime barrier: merely
            // checking an exit flag before a frame leaves a teardown/use gap.
            std::lock_guard lifecycleLock(projectionWorldLifecycleMutex());
            if (consumeWorldExitRequest()) {
                worldExitPending = true;
                return;
            }
            if (projectionDimensionSourceDestroyed() && state.enabled) {
                suspendProjectionDimension(state);
                return;
            }
            hadActiveProjection = state.enabled && static_cast<bool>(state.structure);
            if (auto const bounds = structure::capture::getBounds()) {
                captureBounds.setBounds(
                    BlockPos{bounds->min.x, bounds->min.y, bounds->min.z},
                    BlockPos{bounds->max.x, bounds->max.y, bounds->max.z},
                    0xFF0000FF
                );
            } else {
                captureBounds.clear();
            }
            captureBounds.render(renderContext, renderAlphaLayer);

            if (consumeWorldExitRequest()) {
                worldExitPending = true;
                return;
            }

            if (auto loaded = structure::getLoaded(); loaded && loaded->generation != state.structureGeneration) {
                auto& client = renderContext.mClientInstance;
                auto* player = client.getLocalPlayer();
                if (!player) return;
                auto& session = ProjectionSession::getInstance();
                auto const activationStatus = session.prepareDimensionActivation(
                    loaded->generation,
                    static_cast<int>(player->getDimensionId())
                );
                if (activationStatus == DimensionActivationStatus::Deferred) {
                    return;
                }
                std::unique_ptr<RegionMeshRetention> retained;
                // The old projection and new filtered view must belong to the
                // same world, dimension and immutable source. Workers drain
                // before moving GPU ownership; unrelated loads still reset.
                if(state.enabled && state.structure &&
                   state.level==&player->getLevel() &&
                   state.dimension==&player->getDimension() &&
                   state.structure->sourceBacking && loaded->sourceBacking &&
                   state.structure->sourceBacking==loaded->sourceBacking) {
                    stopMeshWorker();
                    retained=captureRegionMeshReuse(state,loaded);
                }
                resetProjectionState(state);
                bool activated = false;
                {
                    // Level destruction and structure activation must not pass
                    // each other between the exit check and the first use of
                    // the new state's Level/Dimension pointers.
                    std::lock_guard lifecycleLock(projectionWorldLifecycleMutex());
                    if (consumeWorldExitRequest()) {
                        worldExitPending = true;
                    } else {
                        activated = enableStructureProjection(
                            state,
                            renderContext,
                            std::move(loaded)
                        );
                    }
                }
                if (worldExitPending) return;
                if (!activated) {
                    resetProjectionState(state);
                    logger().error("Could not enable loaded structure projection");
                } else {
                    state.pendingRegionReuse=std::move(retained);
                    session.cancelDimensionSuspension();
                    // Publish an owned identity only after native activation and
                    // anchor recording succeeded. Adoption/I/O happens in the
                    // existing Present control plane, never under these locks.
                    auto const committed=structure::detail::StructureSession::getInstance().snapshot();
                    auto const view=structure::capture::getClientViewSnapshot();
                    if(view && committed.loaded==state.structure
                        && committed.loaded->generation==state.structureGeneration){
                        auto const& t=committed.transform;
                        structure::SavedPlacement placement;placement.dimension=state.dimensionId;
                        placement.origin={static_cast<std::int64_t>(state.anchor.x)+t.offsetX,
                            static_cast<std::int64_t>(state.anchor.y)+t.offsetY,
                            static_cast<std::int64_t>(state.anchor.z)+t.offsetZ};
                        placement.rotation=t.rotation;placement.mirror=t.mirror;placement.layerAxis=t.layerAxis;
                        placement.layerMode=t.layerDisplayMode;placement.layer=t.displayLayer;
                        placement.visible=t.visible;placement.countExtras=t.countExtras;
                        structure::schematic::publishProjectionActivation({committed.request,view->worldEpoch,
                            state.structureGeneration,state.activationGeneration,state.dimensionId,
                            committed.loaded->sourcePath,std::move(placement)});
                    }
                    if (activationStatus == DimensionActivationStatus::Resuming) {
                        structure::showActionHint(
                            i18n::Message{i18n::TextKey::ActionHintProjectionRestored},
                            structure::kProjectionLifecycleHintDurationMs
                        );
                    }
                }
            }

            if (!state.enabled) return;
            if (projectionWorldEventsFailed()) {
                structure::detail::StructureSession::getInstance().setStatus(
                    i18n::Message{i18n::TextKey::StatusWorldEventsFailed});
                return;
            }
            auto& client = renderContext.mClientInstance;
            auto const contextStatus = classifyProjectionContext(
                state,
                client,
                client.getLocalPlayer()
            );
            if (contextStatus == ProjectionContextStatus::Unavailable) return;
            if (contextStatus == ProjectionContextStatus::WorldChanged) {
                resetProjectionState(state);
                clearStructure = true;
                return;
            }
            if (contextStatus == ProjectionContextStatus::DimensionChanged) {
                suspendProjectionDimension(state);
                return;
            }
            // The selected report row is a value snapshot. Validate it against
            // the active renderer's world, structure and full placement before
            // reusing the existing single-cell wireframe rendering path.
            std::optional<std::array<int,3>> highlighted;
            auto const view=structure::capture::getClientViewSnapshot();
            auto const loaded=structure::getLoaded();
            if(view && loaded && loaded==state.structure && loaded->generation==state.structureGeneration) {
                auto const transform=structure::detail::StructureSession::getInstance().transform();
                if(auto const target=structure::schematic::highlightTarget(
                    view->worldEpoch,state.dimensionId,state.structureGeneration)) {
                    highlighted=verifierHighlightPosition(*target,{
                        view->worldEpoch,state.dimensionId,state.structureGeneration,
                        {static_cast<std::int64_t>(state.anchor.x)+transform.offsetX,
                         static_cast<std::int64_t>(state.anchor.y)+transform.offsetY,
                         static_cast<std::int64_t>(state.anchor.z)+transform.offsetZ},
                        transform.rotation,transform.mirror,transform.layerAxis,
                        transform.layerDisplayMode,transform.displayLayer,transform.visible,transform.countExtras});
                }
            }
            if(highlighted) {
                if(!state.verifierTargetBounds)state.verifierTargetBounds=std::make_unique<overlay::BoundsWireframe>();
                BlockPos const position{(*highlighted)[0],(*highlighted)[1],(*highlighted)[2]};
                state.verifierTargetBounds->setBounds(position,position,0xFF33FFFFU);
                state.verifierTargetBounds->render(renderContext,renderAlphaLayer);
            } else if(state.verifierTargetBounds) {
                state.verifierTargetBounds->clear();
            }
            // Submit schematic geometry first so the region outlines are
            // visible over translucent ghost blocks in the alpha pass.
            renderProjection(state, renderContext, renderAlphaLayer);
            // Draw the complete enclosing AABB in blue, independently of
            // region visibility (including when every region is OFF).
            // Clip only yellow edges that coincide with the outer 12 edges;
            // keep all inner yellow subdivision edges.
            std::optional<std::pair<render::BoxBoundary,render::BoxBoundary>> outer;
            if(view && loaded && loaded==state.structure &&
               loaded->generation==state.structureGeneration &&
               loaded->sizeX>0 && loaded->sizeY>0 && loaded->sizeZ>0) {
                auto const& boxes=loaded->sourceRegions.empty()
                    ?loaded->regions:loaded->sourceRegions;
                auto const transform=
                    structure::detail::StructureSession::getInstance().transform();
                structure::PlacementTransform placement{
                    {loaded->sizeX,loaded->sizeY,loaded->sizeZ},
                    {static_cast<std::int64_t>(state.anchor.x)+transform.offsetX,
                     static_cast<std::int64_t>(state.anchor.y)+transform.offsetY,
                     static_cast<std::int64_t>(state.anchor.z)+transform.offsetZ},
                    transform.rotation,transform.mirror};
                auto const worldA=placement.toWorld({0,0,0});
                auto const worldB=placement.toWorld({
                    loaded->sizeX-1,loaded->sizeY-1,loaded->sizeZ-1});
                render::BoxBoundary const outerMin{
                    std::min(worldA.x,worldB.x),
                    std::min(worldA.y,worldB.y),
                    std::min(worldA.z,worldB.z)};
                render::BoxBoundary const outerMax{
                    std::max(worldA.x,worldB.x)+1,
                    std::max(worldA.y,worldB.y)+1,
                    std::max(worldA.z,worldB.z)+1};
                // Fail closed rather than narrowing invalid world positions.
                bool const validOuter=outerMin[0]>=-30000000 &&
                    outerMax[0]<=30000001 && outerMin[2]>=-30000000 &&
                    outerMax[2]<=30000001 && outerMin[1]>=-1000000 &&
                    outerMax[1]<=1000001;
                if(validOuter)outer=std::make_pair(outerMin,outerMax);
                if(outer && shouldDrawOverallPlacementBounds(
                    ProjectionSession::getInstance().structureBoundsEnabled(),
                    ProjectionSession::getInstance().regionBoundsEnabled(),
                    boxes.size())) {
                    if(!state.overallPlacementBounds)
                        state.overallPlacementBounds=std::make_unique<overlay::BoundsWireframe>();
                    state.overallPlacementBounds->setBounds(
                        BlockPos{static_cast<int>(outerMin[0]),static_cast<int>(outerMin[1]),static_cast<int>(outerMin[2])},
                        BlockPos{static_cast<int>(outerMax[0]-1),static_cast<int>(outerMax[1]-1),static_cast<int>(outerMax[2]-1)},
                        render::kPlacementOuterBlue);
                    state.overallPlacementBounds->render(renderContext,renderAlphaLayer);
                }else if(state.overallPlacementBounds)state.overallPlacementBounds->clear();
                if(outer && shouldDrawNativeRegionBounds(
                    ProjectionSession::getInstance().structureBoundsEnabled(),
                    ProjectionSession::getInstance().regionBoundsEnabled(),
                    boxes.size())) {
                    if(state.nativeRegionBounds.size()!=boxes.size())
                        state.nativeRegionBounds.resize(boxes.size());
                    for(std::size_t i=0;i<boxes.size();++i) {
                        auto const& r=boxes[i];
                        auto& wire=state.nativeRegionBounds[i];
                        if(r.sizeX<=0 || r.sizeY<=0 || r.sizeZ<=0) {
                            if(wire)wire->clear();
                            continue;
                        }
                        auto const a=placement.toWorld({r.x,r.y,r.z});
                        auto const b=placement.toWorld({
                            static_cast<std::int64_t>(r.x)+r.sizeX-1,
                            static_cast<std::int64_t>(r.y)+r.sizeY-1,
                            static_cast<std::int64_t>(r.z)+r.sizeZ-1});
                        auto const minX=std::min(a.x,b.x),maxX=std::max(a.x,b.x);
                        auto const minY=std::min(a.y,b.y),maxY=std::max(a.y,b.y);
                        auto const minZ=std::min(a.z,b.z),maxZ=std::max(a.z,b.z);
                        if(minX< -30000000 || maxX>30000000 ||
                           minZ< -30000000 || maxZ>30000000 ||
                           minY< -1000000 || maxY>1000000){
                            if(wire)wire->clear();
                            continue;
                        }
                        if(!wire)
                            wire=std::make_unique<overlay::BoundsWireframe>();
                        // Remove ONLY the yellow segments that run along the
                        // blue outer frame, including partial shared edges.
                        auto const mask=render::boxEdgesExcludingOuter(
                            {minX,minY,minZ},
                            {maxX+1,maxY+1,maxZ+1},outerMin,outerMax);
                        wire->setBounds(
                            BlockPos{static_cast<int>(minX),static_cast<int>(minY),static_cast<int>(minZ)},
                            BlockPos{static_cast<int>(maxX),static_cast<int>(maxY),static_cast<int>(maxZ)},
                            render::kPlacementRegionYellow,mask);
                        wire->render(renderContext,renderAlphaLayer);
                    }
                }else state.nativeRegionBounds.clear();
            }else state.nativeRegionBounds.clear();
            if(!outer && state.overallPlacementBounds)
                state.overallPlacementBounds->clear();
            // Selected region remains outlined even if that region is OFF;
            // the bounds come from unfiltered source metadata, not tessellation.
            std::optional<structure::schematic::RegionHighlight> regionBox;
            if(view && loaded && loaded==state.structure &&
               loaded->generation==state.structureGeneration &&
               shouldDrawSelectedRegionHighlight(
                   ProjectionSession::getInstance().structureBoundsEnabled(),
                   ProjectionSession::getInstance().regionBoundsEnabled(),
                   loaded->sourceRegions.empty()
                     ? loaded->regions.size() : loaded->sourceRegions.size())) {
                regionBox=structure::schematic::highlightRegion(
                    view->worldEpoch,state.dimensionId,state.structureGeneration,*loaded);
            }
            if(regionBox){
                if(!state.regionSelectionBounds)
                    state.regionSelectionBounds=std::make_unique<overlay::BoundsWireframe>();
                auto const& b=*regionBox;
                auto const mask=outer
                    ?render::boxEdgesExcludingOuter(
                        {b.min.x,b.min.y,b.min.z},{b.max.x+1,b.max.y+1,b.max.z+1},
                        outer->first,outer->second)
                    :render::kAllBoxWireframeEdges;
                state.regionSelectionBounds->setBounds(
                    BlockPos{static_cast<int>(b.min.x),static_cast<int>(b.min.y),static_cast<int>(b.min.z)},
                    BlockPos{static_cast<int>(b.max.x),static_cast<int>(b.max.y),static_cast<int>(b.max.z)},
                    render::kPlacementRegionYellow,mask);
                state.regionSelectionBounds->render(renderContext,renderAlphaLayer);
            }else if(state.regionSelectionBounds){
                state.regionSelectionBounds->clear();
            }
        }
    );
    if (worldExitPending) {
        resetWorldAfterExit();
        return;
    }
    if (clearStructure) structure::clear();
}

} // namespace lholo::projection::detail
