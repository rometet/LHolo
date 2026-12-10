// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "projection/mesh/NativeMeshDataClone.h"
#include "projection/mesh/ProjectionRenderer.h"
#include "resourcepacks/WorldPackReloadState.h"
#include "render/OverlayMaterials.h"
#include "app/NativeCallbackBoundary.h"
#include "app/ScopeExit.h"

#include "projection/core/ProjectionInternalTypes.h"
#include "projection/core/ProjectionLiquidCompatColor.h"
#include "projection/core/ProjectionLiquidFaceCull.h"
#include "projection/core/ProjectionState.h"
#include "projection/core/ProjectionRegionBoundsPolicy.h"
#include "projection/runtime/ProjectionSession.h"
#include "projection/runtime/ProjectionFrameTiming.h"
#include "structure/StructureLoader.h"
#include "projection/core/ProjectionVisibilityRules.h"
#include "projection/mesh/TransparentQuadSort.h"
#include "projection/mesh/ProjectionGlassLiquidMerge.h"
#include "projection/core/ProjectionCachedDistanceSort.h"
#include "projection/mesh/ProjectionAnimatedBubblePass.h"
#include "projection/core/ProjectedPistonAppearance.h"
#include "projection/core/ProjectedPistonPrefetchCulling.h"
#include "projection/mesh/ProjectedPistonRenderScope.h"
#include "projection/world/ProjectionVirtualWorld.h"
#include "plugin/LHolo.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/common.hpp>

#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/ActorShaderManager.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/blockactor/BlockActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/PistonBlockActorRenderer.h"
#include "mc/client/model/models/PistonArmModel.h"
#include "mc/client/renderer/game/ItemInHandRenderer.h"
#include "mc/common/client/renderer/helpers/MeshHelpers.h"
#include "mc/common/Brightness.h"
#include "mc/client/renderer/game/LevelRenderer.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/deps/core/renderer/RenderMaterialInfo.h"
#include "mc/deps/renderer/ShaderColor.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/minecraft_renderer/framebuilder/dragon/RenderMetadata.h"
#include "mc/deps/minecraft_renderer/renderer/RenderMaterial.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/renderer/hal/interface/DepthStencilStateDescription.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/component/IVanillaRenderBlockActorComponent.h"
#include "ll/api/mod/NativeMod.h"

#include "render/OverlayMaterials.h"
#include "render/ScopedShaderColor.h"

namespace lholo::projection::detail {

namespace {

auto& logger() {
    return LHolo::getInstance().getSelf().getLogger();
}

std::atomic_bool gSignTextResolvedLogged{};
std::atomic_bool gSignTextUnavailableLogged{};
std::atomic_bool gPraxisExactReplayLogged{};
std::atomic_bool gPraxisLiquidMaterialParityLogged{};
std::atomic_bool gLiquidProxyR6Logged{};
std::atomic_bool gAnimatedBubbleR11FailureLogged{};
std::atomic_bool gExactReplayR7Logged{};
std::atomic_bool gTransparentQuadSortLogged{};
std::atomic_bool gTransparentQuadSortFailureLogged{};
std::atomic_bool gTransparentQuadSortSourceFailureLogged{};
std::atomic<std::int64_t> gTransparentSortLastDiagnosticMs{};

// Candidate A remains available as an explicit diagnostic build. Phase 4B
// uses Candidate B and changes only the MaterialPtr passed to Exact Replay.
#if defined(LHOLO_PRAXIS_LIQUID_SIGN_TEXT_DIAGNOSTIC)
inline constexpr PraxisLiquidMaterialCandidate ActivePraxisLiquidMaterial =
    PraxisLiquidMaterialCandidate::SignText;
#else
inline constexpr PraxisLiquidMaterialCandidate ActivePraxisLiquidMaterial =
    PraxisLiquidMaterialCandidate::BlendBlock;
#endif

bool materialExists(mce::MaterialPtr const& material) {
    return material.mRenderMaterialInfoPtr.get() != nullptr;
}

enum class TransparentMeshSortResult : std::uint8_t { Invalid, Unchanged, Changed };

std::optional<std::vector<std::size_t>> transparentMeshPrimitiveOrder(
    mce::MeshData const& data, glm::vec3 camera
) {
    auto const& positions = data.mPositions.get();
    std::size_t const corners = data.mMode == mce::PrimitiveMode::QuadList ? 4U
        : (data.mMode == mce::PrimitiveMode::TriangleList ? 3U : 0U);
    if (!corners) return std::nullopt;
    auto const& indices = data.mIndices.get();
    if (!indices.empty()) {
        return transparentIndexedPrimitiveOrder(
            std::span<glm::vec3 const>{positions.data(), positions.size()},
            std::span<unsigned int const>{indices.data(), indices.size()}, corners, camera);
    }
    return transparentPrimitiveOrder(
        std::span<glm::vec3 const>{positions.data(), positions.size()}, corners, camera);
}

TransparentMeshSortResult sortTransparentMeshDataBackToFront(
    mce::MeshData& data, std::span<std::size_t const> order
) {
    auto& positions = data.mPositions.get();
    std::size_t const corners = data.mMode == mce::PrimitiveMode::QuadList ? 4U
        : (data.mMode == mce::PrimitiveMode::TriangleList ? 3U : 0U);
    if (!corners) return TransparentMeshSortResult::Invalid;
    auto& indices = data.mIndices.get();
    if (!indices.empty()) {
        // Indexed primitives reorder only the index stream, but every enabled
        // vertex stream must still address the same position domain. Reject a
        // malformed native layout before publishing a replacement mesh.
        if (!transparentIndexedStreamsCompatible(data, positions.size())) {
            return TransparentMeshSortResult::Invalid;
        }
        if (order.size() != indices.size() / corners) return TransparentMeshSortResult::Invalid;
        if (!transparentQuadOrderChanged(order)) return TransparentMeshSortResult::Unchanged;
        if (!reorderPrimitiveField(indices, order, corners)) return TransparentMeshSortResult::Invalid;
        return TransparentMeshSortResult::Changed;
    }
    if (order.size() != positions.size() / corners) return TransparentMeshSortResult::Invalid;

    auto const vertexCount = positions.size();
    auto compatible = [vertexCount](auto const& field) {
        return field.empty() || field.size() == vertexCount;
    };
    if (!compatible(data.mNormals.get()) || !compatible(data.mTangents.get())
        || !compatible(data.mColors.get()) || !compatible(data.mBoneId0s.get())
        || !compatible(data.mTextureUVs[0].get()) || !compatible(data.mTextureUVs[1].get())
        || !compatible(data.mTextureUVs[2].get()) || !compatible(data.mPBRTextureIndices.get())
        || !compatible(data.mMERS.get()) || !compatible(data.mGeoType.get())) {
        return TransparentMeshSortResult::Invalid;
    }
    if (!transparentQuadOrderChanged(order)) {
        return TransparentMeshSortResult::Unchanged;
    }

    auto const ordering = order;
    if (!reorderPrimitiveField(positions, ordering, corners)
        || !reorderPrimitiveField(data.mNormals.get(), ordering, corners)
        || !reorderPrimitiveField(data.mTangents.get(), ordering, corners)
        || !reorderPrimitiveField(data.mColors.get(), ordering, corners)
        || !reorderPrimitiveField(data.mBoneId0s.get(), ordering, corners)
        || !reorderPrimitiveField(data.mTextureUVs[0].get(), ordering, corners)
        || !reorderPrimitiveField(data.mTextureUVs[1].get(), ordering, corners)
        || !reorderPrimitiveField(data.mTextureUVs[2].get(), ordering, corners)
        || !reorderPrimitiveField(data.mPBRTextureIndices.get(), ordering, corners)
        || !reorderPrimitiveField(data.mMERS.get(), ordering, corners)
        || !reorderPrimitiveField(data.mGeoType.get(), ordering, corners)) {
        return TransparentMeshSortResult::Invalid;
    }
    return TransparentMeshSortResult::Changed;
}

std::string_view transparentMeshLayoutIssue(mce::MeshData const& data) {
    auto const corners = data.mMode == mce::PrimitiveMode::QuadList ? 4U
        : (data.mMode == mce::PrimitiveMode::TriangleList ? 3U : 0U);
    if (!corners) return "unsupported_primitive_mode";
    auto const& positions = data.mPositions.get();
    if (positions.empty() || positions.size() % corners != 0) {
        return "positions_not_primitive_aligned";
    }
    auto const& indices = data.mIndices.get();
    if (!indices.empty()) {
        if (indices.size() % corners != 0) return "indices_not_primitive_aligned";
        for (auto const index : indices) {
            if (index >= positions.size()) return "index_out_of_range";
        }
    }
    auto const vertexCount = positions.size();
    auto issue = [vertexCount](auto const& field, std::string_view name) {
        return field.empty() || field.size() == vertexCount ? std::string_view{} : name;
    };
    if (auto const value = issue(data.mNormals.get(), "normals_size_mismatch"); !value.empty()) return value;
    if (auto const value = issue(data.mTangents.get(), "tangents_size_mismatch"); !value.empty()) return value;
    if (auto const value = issue(data.mColors.get(), "colors_size_mismatch"); !value.empty()) return value;
    if (auto const value = issue(data.mBoneId0s.get(), "boneIds_size_mismatch"); !value.empty()) return value;
    if (auto const value = issue(data.mTextureUVs[0].get(), "uv0_size_mismatch"); !value.empty()) return value;
    if (auto const value = issue(data.mTextureUVs[1].get(), "uv1_size_mismatch"); !value.empty()) return value;
    if (auto const value = issue(data.mTextureUVs[2].get(), "uv2_size_mismatch"); !value.empty()) return value;
    if (auto const value = issue(data.mPBRTextureIndices.get(), "pbr_size_mismatch"); !value.empty()) return value;
    if (auto const value = issue(data.mMERS.get(), "mers_size_mismatch"); !value.empty()) return value;
    if (auto const value = issue(data.mGeoType.get(), "geoType_size_mismatch"); !value.empty()) return value;
    return "sort_contract_rejected";
}

template<class T>
bool appendTransparentBatchField(
    std::vector<T>& target,std::vector<T> const& source,
    std::size_t before,std::size_t incoming) {
    if(target.empty() && source.empty())return true;
    if(target.size()!=before || source.size()!=incoming)return false;
    target.insert(target.end(),source.begin(),source.end());
    return true;
}

// Preserve existing section/primitive ordering; only coalesce compatible
// *already uploaded* native blend sources. The original GPU meshes remain the
// fallback, and no engine-owned material, texture or buffer is modified.
std::unique_ptr<mce::Mesh> buildTransparentDrawBatch(
    ProjectionState const& state,
    std::span<std::size_t const> orderedSections,
    std::shared_ptr<mce::BufferResourceService> service,
    std::size_t& vertexCount) {
    vertexCount=0;
    if(!service || orderedSections.size()<2 || orderedSections.size()>kTransparentBatchGroupSize)
        return nullptr;
    std::unique_ptr<mce::MeshData> combined;
    for(auto const sectionIndex:orderedSections) {
        if(sectionIndex>=state.sections.size())return nullptr;
        auto const& section=state.sections[sectionIndex];
        auto const blendIndex=static_cast<std::size_t>(RenderBucket::Blend);
        auto const& gpu=section.meshes[blendIndex];
        auto const* source=section.blendSource.get();
        if(section.blendSortUnsupported || !gpu || !gpu->isValid() || !source
            || source->mMode!=mce::PrimitiveMode::QuadList
            || !source->mIndices.get().empty())return nullptr;
        auto const count=source->mPositions.get().size();
        if(count==0 || count%4 || count>kTransparentBatchMaxVertices-vertexCount
            || gpu->mVertexCount.get().value_or(static_cast<unsigned>(count))!=count)
            return nullptr;
        auto part=cloneNativeMeshData(*source);
        if(!section.blendSortOrder.empty()
            && sortTransparentMeshDataBackToFront(*part,section.blendSortOrder)
                != TransparentMeshSortResult::Changed)return nullptr;
        if(!combined) {
            combined=std::move(part);
        } else {
            auto& target=*combined;
            auto const before=target.mPositions.get().size();
            if(target.mMode!=part->mMode
                || target.mFieldEnabled.get()!=part->mFieldEnabled.get()
                || !part->mIndices.get().empty()
                || !appendTransparentBatchField(target.mNormals.get(),part->mNormals.get(),before,count)
                || !appendTransparentBatchField(target.mTangents.get(),part->mTangents.get(),before,count)
                || !appendTransparentBatchField(target.mColors.get(),part->mColors.get(),before,count)
                || !appendTransparentBatchField(target.mBoneId0s.get(),part->mBoneId0s.get(),before,count)
                || !appendTransparentBatchField(target.mTextureUVs[0].get(),part->mTextureUVs[0].get(),before,count)
                || !appendTransparentBatchField(target.mTextureUVs[1].get(),part->mTextureUVs[1].get(),before,count)
                || !appendTransparentBatchField(target.mTextureUVs[2].get(),part->mTextureUVs[2].get(),before,count)
                || !appendTransparentBatchField(target.mPBRTextureIndices.get(),part->mPBRTextureIndices.get(),before,count)
                || !appendTransparentBatchField(target.mMERS.get(),part->mMERS.get(),before,count)
                || !appendTransparentBatchField(target.mGeoType.get(),part->mGeoType.get(),before,count))
                return nullptr;
            target.mPositions.get().insert(target.mPositions.get().end(),
                part->mPositions.get().begin(),part->mPositions.get().end());
            auto& bounds=target.mAABB.get();
            auto const& next=part->mAABB.get();
            for(int axis=0;axis<3;++axis) {
                bounds.first[axis]=std::min(bounds.first[axis],next.first[axis]);
                bounds.second[axis]=std::max(bounds.second[axis],next.second[axis]);
            }
            auto& uvBounds=target.mUVAABB.get();
            auto const& nextUV=part->mUVAABB.get();
            for(int axis=0;axis<2;++axis) {
                uvBounds.first[axis]=std::min(uvBounds.first[axis],nextUV.first[axis]);
                uvBounds.second[axis]=std::max(uvBounds.second[axis],nextUV.second[axis]);
            }
        }
        vertexCount+=count;
    }
    if(!combined || combined->mPositions.get().size()!=vertexCount)return nullptr;
    auto mesh=std::make_unique<mce::Mesh>(
        service,std::move(*combined),false,"LHoloTransparentSectionBatch");
    return mesh->isValid() && mesh->mVertexCount.get().value_or(0u)>0
        ?std::move(mesh):nullptr;
}
mce::RenderMaterial* tryRenderMaterial(mce::MaterialPtr const& material) {
    auto* info = material.mRenderMaterialInfoPtr.get();
    return info ? info->mPtr.get() : nullptr;
}

// R5 A/B experiment: use a material owned only by this projection rather
// than modifying the vanilla ItemInHandRenderer's shared material around a
// deferred GPU draw call. Preserve the source material shader, vertex layout,
// blend factors, sampler states and depth test. Change depth WRITE only.
// Never hold a global cache across texture/resource-pack/world reloads.
mce::MaterialPtr const& projectionPrivateBlendMaterial(
    ProjectionState& state, mce::MaterialPtr const& vanillaBlend
) {
    auto const current = vanillaBlend.mRenderMaterialInfoPtr.get();
    if (!current || !current->mPtr || !current->mPtr->blendStateDescription->enableBlend) {
        return vanillaBlend;
    }
    if (state.glassPrivateBlendMaterial
        && state.glassPrivateBlendBase.lock().get() == current) {
        return *state.glassPrivateBlendMaterial;
    }
    // Do not change the already-live material if a new resource pack makes
    // source creation fail. The original vanilla render material remains safe.
    try {
        // 26.60 does not export RenderMaterial's copy constructor. Select
        // the engine-owned, depth-write-free transparent shader instead of
        // constructing a fake native material or mutating a shared one.
        auto existing = render::resolveNamedMaterial("beacon_beam_transparent", vanillaBlend);
        if (!existing) {
            logger().warn("LHoloGlassR5 missing native beacon_beam_transparent; using vanilla fallback");
            return vanillaBlend;
        }
        auto* resolved = tryRenderMaterial(*existing);
        if (!resolved || !resolved->blendStateDescription->enableBlend
            || !resolved->depthStencilStateDescription->depthTestEnabled
            || static_cast<unsigned>(resolved->depthStencilStateDescription->depthWriteMask) != 0U) {
            logger().warn("LHoloGlassR5 native material lacks transparent depth contract");
            return vanillaBlend;
        }
        state.glassPrivateBlendMaterial = std::make_unique<mce::MaterialPtr>(*existing);
        state.glassPrivateBlendBase = current->weak_from_this();
        logger().info(
            "LHoloGlassR5 nativeMaterial={} depthWrite={} depthTest={} blend={}",
            state.glassPrivateBlendMaterial->mRenderMaterialInfoPtr->mHashedName->getString(),
            static_cast<unsigned>(resolved->depthStencilStateDescription->depthWriteMask),
            resolved->depthStencilStateDescription->depthTestEnabled,
            resolved->blendStateDescription->enableBlend
        );
        return *state.glassPrivateBlendMaterial;
    } catch (std::exception const& exception) {
        logger().warn("LHoloGlassR5 privateMaterial=0 fallback=vanilla reason={}", exception.what());
        return vanillaBlend;
    } catch (...) {
        logger().warn("LHoloGlassR5 privateMaterial=0 fallback=vanilla reason=unknown");
        return vanillaBlend;
    }
}

OffscreenCaptureDescription const& emptyOffscreenCaptureDescription() {
    using Storage = decltype(dragon::RenderMetadata::mOffscreenCaptureDescription);
    static Storage empty{};
    return empty.get();
}

// The correction shells carry no real UVs, but their overlay materials still
// sample texture slot 0 for the alpha test: an empty variant leaves the
// missing-texture checkerboard bound there, so lookups depended on stale slot
// state. The white texture comes from render/OverlayMaterials.h; the section
// builder aims every overlay vertex at its center so the sampler reads exactly
// (1,1,1,1) and never discards.

// Temporarily turns off depth testing on a shared render material so correction
// overlay geometry draws through world blocks (X-ray), restoring it when the scope ends.
// This scope runs inside the LevelRenderer hook and restores on C++ unwind.
// The engine's consumption/serialization of shared material state requires
// real-device validation; synchronous C++ scope alone does not prove it.
class ScopedNoDepthTest {
public:
    ScopedNoDepthTest(mce::MaterialPtr const& material, bool enable) {
        if (!enable || !materialExists(material)) return;
        mMaterial = tryRenderMaterial(material);
        if (!mMaterial) return;
        auto& description = mMaterial->depthStencilStateDescription.get();
        mSaved = description.depthTestEnabled;
        description.depthTestEnabled = false;
    }
    ~ScopedNoDepthTest() {
        if (!mMaterial) return;
        mMaterial->depthStencilStateDescription.get().depthTestEnabled = mSaved;
    }
    ScopedNoDepthTest(ScopedNoDepthTest const&) = delete;
    ScopedNoDepthTest& operator=(ScopedNoDepthTest const&) = delete;

private:
    mce::RenderMaterial* mMaterial{};
    bool                 mSaved{};
};



template <class Value>
bool appendMatchingNativeField(
    std::vector<Value>&       destination,
    std::vector<Value> const& source
) {
    if (destination.empty() != source.empty()) return false;
    destination.insert(destination.end(), source.begin(), source.end());
    return true;
}

bool appendPraxisExactReplayStream(
    PraxisCompatLiquidSectionData&       destination,
    PraxisCompatLiquidSectionData const& source
) {
    if (!destination.ready() || !source.ready()) return false;
    auto& destinationData = *destination.nativeStream;
    auto const& sourceData = *source.nativeStream;
    auto const counts = combineReplayCounts(
        destinationData.mPositions.get().size(), sourceData.mPositions.get().size(),
        destination.tessellatorState.maxVertexCount, source.tessellatorState.maxVertexCount
    );
    if (!counts) return false;
    if (destinationData.mMode != sourceData.mMode
        || destinationData.mFieldEnabled.get() != sourceData.mFieldEnabled.get()
        || destination.tessellatorState.isFormatFixed
            != source.tessellatorState.isFormatFixed
        || destination.tessellatorState.hasNormals
            != source.tessellatorState.hasNormals
        || destination.tessellatorState.indexPhase
            != source.tessellatorState.indexPhase
        || destination.tessellatorState.noColor
            != source.tessellatorState.noColor
        || destination.tessellatorState.buildFaceData
            != source.tessellatorState.buildFaceData
        || destination.tessellatorState.quadInfo.empty()
            != source.tessellatorState.quadInfo.empty()) {
        return false;
    }

    destinationData.mPositions.get().insert(
        destinationData.mPositions.get().end(),
        sourceData.mPositions.get().begin(),
        sourceData.mPositions.get().end()
    );
    if (!appendMatchingNativeField(
            destinationData.mNormals.get(), sourceData.mNormals.get()
        )
        || !appendMatchingNativeField(
            destinationData.mTangents.get(), sourceData.mTangents.get()
        )
        || !appendMatchingNativeField(
            destinationData.mColors.get(), sourceData.mColors.get()
        )
        || !appendMatchingNativeField(
            destinationData.mBoneId0s.get(), sourceData.mBoneId0s.get()
        )
        || !appendMatchingNativeField(
            destinationData.mTextureUVs[0].get(), sourceData.mTextureUVs[0].get()
        )
        || !appendMatchingNativeField(
            destinationData.mTextureUVs[1].get(), sourceData.mTextureUVs[1].get()
        )
        || !appendMatchingNativeField(
            destinationData.mTextureUVs[2].get(), sourceData.mTextureUVs[2].get()
        )
        || !appendMatchingNativeField(
            destinationData.mPBRTextureIndices.get(),
            sourceData.mPBRTextureIndices.get()
        )
        || !appendMatchingNativeField(
            destinationData.mMERS.get(), sourceData.mMERS.get()
        )
        || !appendMatchingNativeField(
            destinationData.mGeoType.get(), sourceData.mGeoType.get()
        )) {
        return false;
    }
    destination.derivedColors.insert(
        destination.derivedColors.end(),
        source.derivedColors.begin(),
        source.derivedColors.end()
    );
    destination.liquidKinds.insert(
        destination.liquidKinds.end(),
        source.liquidKinds.begin(),
        source.liquidKinds.end()
    );
    destination.tessellatorState.quadInfo.insert(
        destination.tessellatorState.quadInfo.end(),
        source.tessellatorState.quadInfo.begin(),
        source.tessellatorState.quadInfo.end()
    );
    destination.tessellatorState.count = counts->vertices;
    destination.tessellatorState.maxVertexCount = counts->capacity;
    return destination.ready();
}

void refreshPraxisExactReplayBounds(PraxisCompatLiquidSectionData& data) {
    auto& meshData = *data.nativeStream;
    auto const& positions = meshData.mPositions.get();
    auto minimum = positions.front();
    auto maximum = positions.front();
    for (auto const& position : positions) {
        minimum = glm::min(minimum, position);
        maximum = glm::max(maximum, position);
    }
    meshData.mAABB.get() = {minimum, maximum};

    auto const& uv0 = meshData.mTextureUVs[0].get();
    auto uvMinimum = uv0.front();
    auto uvMaximum = uv0.front();
    for (auto const& uv : uv0) {
        uvMinimum = glm::min(uvMinimum, uv);
        uvMaximum = glm::max(uvMaximum, uv);
    }
    meshData.mUVAABB.get() = {uvMinimum, uvMaximum};
}

template <class Value>
void compactPraxisAggregatePerVertexField(
    std::vector<Value>&                 field,
    std::span<std::uint8_t const>       removeQuads
) {
    compactLiquidQuadField(field, removeQuads, 4U);
}

template <class Value>
void compactPraxisAggregatePerQuadField(
    std::vector<Value>&                 field,
    std::span<std::uint8_t const>       removeQuads
) {
    compactLiquidQuadField(field, removeQuads, 1U);
}

std::unique_ptr<PraxisCompatLiquidSectionData> clonePraxisExactReplayData(
    PraxisCompatLiquidSectionData const& source
) {
    if (!source.nativeStream) return {};
    auto clone = std::make_unique<PraxisCompatLiquidSectionData>();
    clone->nativeStream = cloneNativeMeshData(*source.nativeStream);
    clone->derivedColors = source.derivedColors;
    clone->liquidKinds = source.liquidKinds;
    clone->tessellatorState = source.tessellatorState;
    return clone;
}

struct PraxisAggregateBoundaryCullResult {
    bool        valid{};
    std::size_t verticesBefore{};
    std::size_t verticesCulled{};
    std::size_t verticesAfter{};
    std::size_t facePairsCulled{};
};

PraxisAggregateBoundaryCullResult cullPraxisAggregateBoundaryFaces(
    PraxisCompatLiquidSectionData& data,
    NativeLiquidFaceCullMask const* cachedMask,
    NativeLiquidFaceCullMask& computedMask
) {
    PraxisAggregateBoundaryCullResult result{};
    if (!data.ready()) return result;

    auto& meshData = *data.nativeStream;
    auto& positions = meshData.mPositions.get();
    result.verticesBefore = positions.size();
    result.verticesAfter = result.verticesBefore;
    if (!meshData.mIndices.get().empty()) return result;

    std::array<std::size_t, 10> const fieldCounts{
        meshData.mNormals.get().size(),
        meshData.mTangents.get().size(),
        meshData.mColors.get().size(),
        meshData.mBoneId0s.get().size(),
        meshData.mTextureUVs[0].get().size(),
        meshData.mTextureUVs[1].get().size(),
        meshData.mTextureUVs[2].get().size(),
        meshData.mPBRTextureIndices.get().size(),
        meshData.mMERS.get().size(),
        meshData.mGeoType.get().size()
    };
    auto const vertexCount = positions.size();
    auto const quadCount = vertexCount / 4U;
    if (!nativeLiquidPerVertexFieldCountsMatch(vertexCount, fieldCounts)
        || data.derivedColors.size() != vertexCount
        || data.liquidKinds.size() != vertexCount
        || (!data.tessellatorState.quadInfo.empty()
            && data.tessellatorState.quadInfo.size() != quadCount)) {
        return result;
    }

    auto freshMask = cachedMask ? NativeLiquidFaceCullMask{} : buildNativeLiquidInternalFaceCullMask(
        std::span<glm::vec3 const>{positions.data(), positions.size()},
        NativeLiquidFullFaceTolerance, std::span<PraxisCompatLiquidKind const>{data.liquidKinds}
    );
    auto const& cullMask = cachedMask ? *cachedMask : freshMask;
    if (!cullMask.valid || cullMask.removeQuads.size() != quadCount
        || cullMask.removedVertices() >= vertexCount) {
        return result;
    }

    compactPraxisAggregatePerVertexField(positions, cullMask.removeQuads);
    compactPraxisAggregatePerVertexField(
        meshData.mNormals.get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        meshData.mTangents.get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        meshData.mColors.get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        meshData.mBoneId0s.get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        meshData.mTextureUVs[0].get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        meshData.mTextureUVs[1].get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        meshData.mTextureUVs[2].get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        meshData.mPBRTextureIndices.get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        meshData.mMERS.get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        meshData.mGeoType.get(), cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        data.derivedColors, cullMask.removeQuads
    );
    compactPraxisAggregatePerVertexField(
        data.liquidKinds, cullMask.removeQuads
    );
    compactPraxisAggregatePerQuadField(
        data.tessellatorState.quadInfo, cullMask.removeQuads
    );

    auto const finalVertexCount = positions.size();
    if (finalVertexCount > std::numeric_limits<std::uint32_t>::max()) {
        return result;
    }
    data.tessellatorState.count = static_cast<std::uint32_t>(finalVertexCount);
    data.tessellatorState.maxVertexCount =
        static_cast<std::uint32_t>(finalVertexCount);
    refreshPraxisExactReplayBounds(data);
    if (!data.ready()) return result;

    result.valid = true;
    result.verticesCulled = cullMask.removedVertices();
    result.verticesAfter = finalVertexCount;
    result.facePairsCulled = cullMask.facePairs;
    if (!cachedMask) computedMask = std::move(freshMask);
    return result;
}

std::unique_ptr<PraxisCompatLiquidSectionData> buildPraxisExactReplayAggregate(
    ProjectionState&                   state,
    std::span<std::size_t const>       sections
) {
    if (state.praxisCompatLiquidAggregateDirty) state.praxisCompatLiquidBoundaryMaskCache.clear();
    // Reject an oversized batch before copying streams. The caller will replay
    // each original section, preserving geometry and the native int begin ABI.
    ReplayCounts aggregateCounts{};
    std::vector<LiquidSectionQuadCount> sectionQuadCounts;
    sectionQuadCounts.reserve(sections.size());
    for (auto const section : sections) {
        if (section >= state.praxisCompatLiquidSections.size()) return {};
        auto const& source = state.praxisCompatLiquidSections[section];
        if (!source || !source->ready()) return {};
        auto const combined = combineReplayCounts(
            aggregateCounts.vertices, source->nativeStream->mPositions.get().size(),
            aggregateCounts.capacity, source->tessellatorState.maxVertexCount
        );
        if (!combined) return {};
        aggregateCounts = *combined;
        sectionQuadCounts.push_back({section, source->nativeStream->mPositions.get().size() / 4U});
    }
    std::unique_ptr<PraxisCompatLiquidSectionData> result;
    for (auto const section : sections) {
        if (section >= state.praxisCompatLiquidSections.size()) return {};
        auto const& source = state.praxisCompatLiquidSections[section];
        if (!source || !source->ready()) return {};
        if (!result) {
            result = std::make_unique<PraxisCompatLiquidSectionData>();
            result->nativeStream = cloneNativeMeshData(
                *source->nativeStream
            );
            result->derivedColors = source->derivedColors;
            result->liquidKinds = source->liquidKinds;
            result->tessellatorState = source->tessellatorState;
        } else if (!appendPraxisExactReplayStream(*result, *source)) {
            return {};
        }
    }
    if (!result || !result->ready()) return {};

    auto const cachedMask = state.praxisCompatLiquidBoundaryMaskCache.forOrder(sectionQuadCounts);
    NativeLiquidFaceCullMask computedMask;
    auto candidate = clonePraxisExactReplayData(*result);
    auto const boundaryCull = candidate
        ? cullPraxisAggregateBoundaryFaces(*candidate, cachedMask ? &*cachedMask : nullptr, computedMask)
        : PraxisAggregateBoundaryCullResult{};
    auto& telemetry = state.nativeLiquidTelemetry;
    telemetry.praxisCompatAggregateVerticesBeforeBoundaryCull =
        result->nativeStream->mPositions.get().size();
    if (boundaryCull.valid && candidate && candidate->ready()) {
        telemetry.praxisCompatAggregateVerticesBeforeBoundaryCull =
            boundaryCull.verticesBefore;
        telemetry.praxisCompatAggregateVerticesBoundaryCulled =
            boundaryCull.verticesCulled;
        telemetry.praxisCompatAggregateVerticesAfterBoundaryCull =
            boundaryCull.verticesAfter;
        telemetry.praxisCompatAggregateBoundaryFacePairsCulled =
            boundaryCull.facePairsCulled;
        telemetry.praxisCompatAggregateBoundaryCullSkipped = 0U;
        if (!cachedMask && !state.praxisCompatLiquidBoundaryMaskCache.remember(sectionQuadCounts, computedMask)) {
            state.praxisCompatLiquidBoundaryMaskCache.clear();
        }
        result = std::move(candidate);
    } else {
        telemetry.praxisCompatAggregateVerticesBoundaryCulled = 0U;
        telemetry.praxisCompatAggregateVerticesAfterBoundaryCull =
            telemetry.praxisCompatAggregateVerticesBeforeBoundaryCull;
        telemetry.praxisCompatAggregateBoundaryFacePairsCulled = 0U;
        telemetry.praxisCompatAggregateBoundaryCullSkipped = 1U;
        refreshPraxisExactReplayBounds(*result);
    }
    if (!cachedMask) logger().info(
        "PRAXIS_LIQUID_BOUNDARY_CULL before={} culled={} after={} pairs={} sections={} skipped={}",
        telemetry.praxisCompatAggregateVerticesBeforeBoundaryCull,
        telemetry.praxisCompatAggregateVerticesBoundaryCulled,
        telemetry.praxisCompatAggregateVerticesAfterBoundaryCull,
        telemetry.praxisCompatAggregateBoundaryFacePairsCulled,
        sections.size(),
        telemetry.praxisCompatAggregateBoundaryCullSkipped
    );
    return result;
}

struct PraxisExactReplaySubmitResult {
    std::uint64_t vertices{};
    std::uint64_t replayMicros{};
    std::uint64_t submitMicros{};
};

template<class QuadInfo>
bool applyNativeReplayQuadOrder(
    mce::MeshData& replayData, std::vector<QuadInfo>& quadInfo,
    std::span<std::size_t const> order
) {
    if (order.empty() || !transparentQuadOrderChanged(order)) return true;
    // Transactional staging: a failed layout/allocation keeps both original
    // replay streams and face metadata. Canonical data and cull caches never
    // observe this permutation.
    auto candidate = cloneNativeMeshData(replayData);
    auto metadata = quadInfo;
    if (!reorderQuadVertexField(candidate->mPositions.get(), order)
        || !reorderQuadVertexField(candidate->mNormals.get(), order)
        || !reorderQuadVertexField(candidate->mTangents.get(), order)
        || !reorderQuadVertexField(candidate->mColors.get(), order)
        || !reorderQuadVertexField(candidate->mBoneId0s.get(), order)
        || !reorderQuadVertexField(candidate->mTextureUVs[0].get(), order)
        || !reorderQuadVertexField(candidate->mTextureUVs[1].get(), order)
        || !reorderQuadVertexField(candidate->mTextureUVs[2].get(), order)
        || !reorderQuadVertexField(candidate->mPBRTextureIndices.get(), order)
        || !reorderQuadVertexField(candidate->mMERS.get(), order)
        || !reorderQuadVertexField(candidate->mGeoType.get(), order)
        || !reorderReplayQuadMetadata(metadata, order)) return false;
    // Standard-vector swaps commit without calling an engine MeshData move
    // assignment. No allocation or native submission occurs during commit.
    replayData.mPositions.get().swap(candidate->mPositions.get());
    replayData.mNormals.get().swap(candidate->mNormals.get());
    replayData.mTangents.get().swap(candidate->mTangents.get());
    replayData.mColors.get().swap(candidate->mColors.get());
    replayData.mBoneId0s.get().swap(candidate->mBoneId0s.get());
    replayData.mTextureUVs[0].get().swap(candidate->mTextureUVs[0].get());
    replayData.mTextureUVs[1].get().swap(candidate->mTextureUVs[1].get());
    replayData.mTextureUVs[2].get().swap(candidate->mTextureUVs[2].get());
    replayData.mPBRTextureIndices.get().swap(candidate->mPBRTextureIndices.get());
    replayData.mMERS.get().swap(candidate->mMERS.get());
    replayData.mGeoType.get().swap(candidate->mGeoType.get());
    quadInfo.swap(metadata);
    return true;
}



PraxisExactReplaySubmitResult submitPraxisExactReplayImmediately(
    ScreenContext&                       screenContext,
    PraxisCompatLiquidSectionData const& data,
    mce::MaterialPtr const&              material,
    mce::TexturePtr const&               terrainTexture,
    glm::vec3                            localCamera,
    NativeReplaySortBudget&              sortBudget
) {
    PraxisExactReplaySubmitResult result{};
    if (!data.ready()) return result;
    auto const replayStarted = std::chrono::steady_clock::now();
    // Do not borrow ScreenContext's shared Tessellator here. Minecraft reuses
    // that object for later UI/item rendering in the same frame; Exact Replay
    // replaces MeshData and several format/quad flags, and leaking any of that
    // state corrupts inventory rendering. Use an isolated Tessellator backed by
    // the same BufferResourceService instead.
    Tessellator tessellator{
        screenContext.tessellator.mBufferResourceService
    };
    auto const vertexCount = data.nativeStream->mPositions.get().size();
    tessellator.begin(
        Tessellator::DebugContextCallback{},
        mce::PrimitiveMode::QuadList,
        static_cast<int>(vertexCount),
        true
    );
    auto replayData = cloneNativeMeshData(*data.nativeStream);
    replayData->mColors.get() = data.derivedColors;
    auto replayQuadInfo = data.tessellatorState.quadInfo;
    try {
        auto const order = nativeReplayQuadOrder(data.cameraSort,
            std::span<glm::vec3 const>{data.nativeStream->mPositions.get()}, localCamera, sortBudget);
        if (!applyNativeReplayQuadOrder(*replayData, replayQuadInfo, order)) {
            data.cameraSort.unsupported = true;
            logger().warn("NATIVE_REPLAY_PRIMITIVE_SORT incompatible metadata; native order retained");
        }
    } catch (...) {
        // Staging has not committed. Keep the accepted replay path on failure.
        data.cameraSort.keyValid = false;
        data.cameraSort.order.clear();
    }
    swapNativeMeshDataFields(tessellator.mMeshData.get(), *replayData);
    tessellator.mIsFormatFixed = data.tessellatorState.isFormatFixed;
    tessellator.mHasNormals = data.tessellatorState.hasNormals;
    tessellator.mIndexPhase = data.tessellatorState.indexPhase;
    tessellator.mNoColor = data.tessellatorState.noColor;
    tessellator.mBuildFaceData = data.tessellatorState.buildFaceData;
    tessellator.mQuadFacing = data.tessellatorState.quadFacing;
    tessellator.mQuadTwoSided = data.tessellatorState.quadTwoSided;
    tessellator.mCurQuadVertex = data.tessellatorState.curQuadVertex;
    tessellator.mCount = static_cast<std::uint32_t>(vertexCount);
    tessellator.mMaxVertexCount = std::max(
        static_cast<std::uint32_t>(vertexCount),
        data.tessellatorState.maxVertexCount
    );
    tessellator.mFaceCenterAccumulator =
        data.tessellatorState.faceCenterAccumulator;
    tessellator.mQuadInfoList.get() = std::move(replayQuadInfo);
    result.vertices = vertexCount;
    result.replayMicros = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - replayStarted
        ).count()
    );

    // This explicit TexturePtr reference-list overload is the typed 26.51
    // equivalent of the texture-ref MeshHelpers entry used by old Praxis. It
    // is a different exported overload from TextureVariant + generation mode.
    auto const submitStarted = std::chrono::steady_clock::now();
    resourcepacks::state().submitted(resourcepacks::Domain::Projection);
    // 26.60 exports the TextureVariant overload, not the legacy texture-ref list.
    // Own a copy of the active atlas handle for this submission only.
    render::TextureVariant const texture{terrainTexture};
    MeshHelpers::renderMeshImmediately(
        screenContext,
        tessellator,
        material,
        texture,
        emptyOffscreenCaptureDescription()
    );
    result.submitMicros = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - submitStarted
        ).count()
    );
    return result;
}

} // namespace

void submitProjectedBlockActorPass(
    ProjectionState&        state,
    BaseActorRenderContext& renderContext,
    BlockSource&            region,
    Vec3 const&             camera,
    float                   structureOpacity,
    bool                    renderAlphaLayer
) {
    resourcepacks::state().submitted(resourcepacks::Domain::Projection);
    if (state.projectedBlockActors.empty()
        || !state.worldLookup
        || !state.expectedWorldBlockActors) {
        return;
    }

    auto const actorPassStarted = std::chrono::steady_clock::now();
    std::uint64_t pistonDispatches{}, otherDispatches{};
    // Use the same current camera-relative VP convention as section culling.
    // Missing matrices leave the frustum invalid and keep all pistons visible.
    ProjectionFrustum pistonFrustum;
    auto const& actorCamera = renderContext.mScreenContext.camera;
    if (!actorCamera.viewMatrixStack->stack->empty()
        && !actorCamera.projectionMatrixStack->stack->empty()) {
        pistonFrustum = ProjectionFrustum::fromViewProjection(
            actorCamera.getProjectionMatrix() * (*actorCamera.viewMatrixStack->top()._m));
    }
    mce::MaterialPtr noForcedMaterial{renderContext.mItemInHandRenderer.mMatBlendBlock.get()};
    noForcedMaterial.mRenderMaterialInfoPtr.reset();
    auto& dispatcher = renderContext.mBlockEntityRenderDispatcher;
    ScopedRegionWriteSuppression projectedWrites;
    ScopedTessellationBlocks blockActorWorldScope(
        *state.worldLookup,
        *state.expectedWorldBlockActors
    );
    for (auto const& projected : state.projectedBlockActors) {
        if (!projected.actor || !projected.block
            || projected.structureIndex >= state.correctionStates.size()
            || projected.structureIndex >= state.missingLayers.size()) {
            continue;
        }
        // Old projected actors obey the same layer upload barrier as meshes.
        // Retaining actors across layer changes must never show a hidden one
        // before its section's matching GPU revision is ready.
        if (projected.structureIndex < state.blockToSection.size()) {
            auto const section = state.blockToSection[projected.structureIndex];
            if (section < state.sections.size() && state.sections[section].layerStale)
                continue;
        }
        // Phase 16: only piston models receive conservative 16-block-expanded
        // frustum culling. Unlike the reverted Phase 13 optimization, this
        // never changes regular meshes, comparison colors or other actors.
        // Unknown source-to-section mappings must remain visible.
        if (!projectedPistonMayRender(
                projected.pistonCandidate, projected.structureIndex,
                state.blockToSection, state.sections.size(),
                [&](std::size_t section) { return state.sections[section].prefetchVisible; })) {
            continue;
        }
        if (projected.pistonCandidate) {
            // Piston ghost models have no opaque pass when opacity < 1.
            // Avoid touching 10k native render components in that pass.
            if (projectedPistonPass(structureOpacity, renderAlphaLayer)
                == ProjectedPistonPass::Skip) continue;
            // A section can straddle the view and contain many out-of-view
            // pistons. The actual piston head cannot extend beyond the
            // 3-block-expanded world cell tested here.
            if (!projectedPistonCellVisible(pistonFrustum, camera,
                    {static_cast<float>(projected.position.x),
                     static_cast<float>(projected.position.y),
                     static_cast<float>(projected.position.z)})) continue;
        }
        try {
            auto* renderComponent = projected.actor->_getRenderComponent();
            if (!state.buildBodyShouldRender(projected.structureIndex) || !renderComponent) {
                continue;
            }
            auto const rendererId = renderComponent->getRendererId();
            if (static_cast<unsigned int>(rendererId)
                >= static_cast<unsigned int>(BlockActorRendererId::Count)) {
                continue;
            }
            if (!dispatcher.mRenderers.get()[rendererId]
                || !renderComponent->isWithinRenderDistance(camera)) {
                continue;
            }
            auto const isPiston = rendererId == BlockActorRendererId::PistonArm;
            auto const pistonPass = isPiston
                ? projectedPistonPass(structureOpacity, renderAlphaLayer)
                : ProjectedPistonPass::Native;
            if (pistonPass == ProjectedPistonPass::Skip) continue;
            // PistonArmModel uses its own default material, not the terrain
            // mesh vertex-alpha path. Apply appearance at renderArm entry,
            // after the native renderer has prepared its lighting/texture.
            auto const& pistonBlend = renderContext.mItemInHandRenderer.mMatBlendBlockNoColor.get();
            auto* pistonRenderer = isPiston
                ? static_cast<PistonBlockActorRenderer*>(dispatcher.mRenderers.get()[rendererId].get())
                : nullptr;
            if (isPiston) ++pistonDispatches;
            else ++otherDispatches;
            auto const dispatchNative = [&]() {            dispatcher.render(
                renderContext,
                region,
                *renderComponent,
                *projected.block,
                // Keep the native opaque dispatcher selection while moving
                // this single projected model to LHolo's alpha callback.
                pistonPass == ProjectedPistonPass::Ghost ? false : renderAlphaLayer,
                noForcedMaterial,
                nullptr,
                -1,
                std::nullopt
            );            };
            if (pistonPass == ProjectedPistonPass::Ghost && pistonRenderer
                && render::materialExists(pistonBlend)) {
                // renderArm is not exported on 26.60. We already own the
                // projected dispatcher call, so scope the native model's
                // render materials here rather than hooking a missing symbol.
                auto& model = pistonRenderer->mPistonArm.get();
                auto& variants = model.mMaterialVariants.get();
                auto& skinning = variants.mSkinningMaterialPtr->mRenderMaterialInfoPtr;
                auto& skinningColor = variants.mSkinningColorMaterialPtr->mRenderMaterialInfoPtr;
                auto const savedSkinning = skinning;
                auto const savedColor = skinningColor;
                app::ScopeExit restoreVariants{[&]() noexcept {
                    skinning = savedSkinning;
                    skinningColor = savedColor;
                }};
                skinning = pistonBlend.mRenderMaterialInfoPtr;
                skinningColor = pistonBlend.mRenderMaterialInfoPtr;
                auto& shader = renderContext.mScreenContext.currentShaderColor;
                ScopedPistonAppearance appearance{
                    model.mDefaultMaterial->mRenderMaterialInfoPtr,
                    pistonBlend.mRenderMaterialInfoPtr,
                    shader.color.get(),shader.dirty,structureOpacity
                };
                dispatchNative();
            } else {
                dispatchNative();
            }
        } catch (std::exception const& exception) {
            app::reportNativeCallbackFailure("projected block actor render", exception.what());
        } catch (...) {
            app::reportNativeCallbackFailure("projected block actor render", "unknown C++ exception");
        }
    }
    auto const actorPassUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - actorPassStarted).count();
    projectedActorPassTiming().record(
        static_cast<std::uint64_t>(actorPassUs),
        state.projectedBlockActors.size(), pistonDispatches, otherDispatches);
}

void submitProjectionMeshPass(
    ProjectionState&        state,
    BaseActorRenderContext& renderContext,
    IClientInstance&        client,
    BlockPos const&         renderOrigin,
    Vec3 const&             camera,
    float                   structureOpacity,
    bool                    renderAlphaLayer,
    bool                    structureBoundsEnabled,
    bool                    correctionSeeThrough,
    bool                    missingSeeThrough
) {
    resourcepacks::state().submitted(resourcepacks::Domain::Projection);
    if (!state.terrainTextureVariant || state.sections.empty()) return;

    auto& itemRenderer = renderContext.mItemInHandRenderer;
    auto const& blendMaterial = itemRenderer.mMatBlendBlock.get();
    // R7: Exact Replay submits *before* the regular translucent ghost meshes.
    // Resolve the R5 projection-owned material before native liquid submission,
    // not after it.  Both can then share depthTest=on, blend=on, depthWrite=off
    // without mutating the vanilla material used by Minecraft.
    auto const& projectedBlendMaterial = renderAlphaLayer
        ? projectionPrivateBlendMaterial(state, blendMaterial)
        : blendMaterial;

    // Interleave native glass and Exact Replay liquid faces in mixed sections.
    prepareMixedGlassLiquidMeshes(state, renderContext);
    auto worldCenter = [&](std::size_t section) {
        return Vec3{
            static_cast<float>(renderOrigin.x) + state.sections[section].center.x,
            static_cast<float>(renderOrigin.y) + state.sections[section].center.y,
            static_cast<float>(renderOrigin.z) + state.sections[section].center.z
        };
    };
    auto distanceSquared = [&](Vec3 const& point) {
        auto const dx = point.x - camera.x;
        auto const dy = point.y - camera.y;
        auto const dz = point.z - camera.z;
        return dx * dx + dy * dy + dz * dz;
    };

    // PraxisExactReplay preserves every typed native stream, replaces packed
    // color only, and submits all compatible sections as one texture-ref batch.
    // Retained meshes exist only for a section whose exact build failed, or in
    // the explicit retained diagnostic build.
    std::vector<std::size_t> nativeLiquidSections;
    if (renderAlphaLayer) {
        NativeReplaySortBudget replaySortBudget;
        glm::vec3 const replayLocalCamera{
            camera.x - static_cast<float>(renderOrigin.x),
            camera.y - static_cast<float>(renderOrigin.y),
            camera.z - static_cast<float>(renderOrigin.z)
        };
        auto& telemetry = state.nativeLiquidTelemetry;
        telemetry.praxisCompatImmediateSubmitsPerFrame = 0;
        telemetry.praxisCompatVerticesReplayedPerFrame = 0;
        telemetry.praxisCompatReplayMicros = 0;
        telemetry.praxisCompatSubmitMicros = 0;
        if (!state.nativeLiquidCandidateCacheValid
            || state.nativeLiquidCandidateActivation != state.activationGeneration
            || state.nativeLiquidCandidateMeshRevision != state.meshUploadRevision
            || state.nativeLiquidCandidateSectionCount != state.sections.size()) {
            state.nativeLiquidCandidateSections.clear();
            auto const nativeLiquidSectionCount = std::min({
                state.sections.size(),
                state.nativeLiquidSectionMeshes.size(),
                state.praxisCompatLiquidSections.size()
            });
            for (std::size_t section = 0; section < nativeLiquidSectionCount; ++section) {
                auto const& mesh = state.nativeLiquidSectionMeshes[section];
                auto const* compat = state.praxisCompatLiquidSections[section].get();
                if ((mesh && mesh->isValid()) || (compat && compat->ready()))
                    state.nativeLiquidCandidateSections.push_back(section);
            }
            state.nativeLiquidCandidateActivation = state.activationGeneration;
            state.nativeLiquidCandidateMeshRevision = state.meshUploadRevision;
            state.nativeLiquidCandidateSectionCount = state.sections.size();
            state.nativeLiquidCandidateCacheValid = true;
        }
        for (auto const section : state.nativeLiquidCandidateSections) {
            if (state.sections[section].renderVisible
                && !glassLiquidMergedReady(state, section))
                nativeLiquidSections.push_back(section);
        }
        std::sort(
            nativeLiquidSections.begin(),
            nativeLiquidSections.end(),
            [&](std::size_t lhs, std::size_t rhs) {
                return distanceSquared(worldCenter(lhs)) > distanceSquared(worldCenter(rhs));
            }
        );
        if (!nativeLiquidSections.empty()) {
            // Liquid submissions precede the normal-mesh guard below.
            // Prime the same actor constants before this native liquid family.
            if (auto* player = client.getLocalPlayer()) {
                ActorShaderManager::setupShaderParameters(
                    renderContext.mScreenContext,
                    renderContext,
                    *player,
                    mce::Color{1.0f, 1.0f, 1.0f, 0.0f},
                    1.0f,
                    Brightness::MAX(),
                    std::nullopt
                );
            }
            auto const signText = render::resolveSignTextMaterial(blendMaterial);
            {
                auto const signTextReady = signText && tryRenderMaterial(*signText) != nullptr;
                auto const blendMaterialReady =
                    tryRenderMaterial(blendMaterial) != nullptr;
                auto const* exactReplayMaterial =
                    ActivePraxisLiquidMaterial
                            == PraxisLiquidMaterialCandidate::BlendBlock
                        ? &projectedBlendMaterial
                        : (signText ? &*signText : nullptr);
                auto const exactReplayMaterialReady =
                    liquidReplayMaterialReady(ActivePraxisLiquidMaterial, signTextReady, blendMaterialReady);
                telemetry.nativeLiquidSignTextResolved = signTextReady ? 1U : 0U;
                telemetry.praxisCompatSignTextResolved = signTextReady ? 1U : 0U;
                telemetry.praxisLiquidMaterialSignTextReady =
                    signTextReady ? 1U : 0U;
                telemetry.praxisLiquidMaterialBlendReady =
                    blendMaterialReady ? 1U : 0U;
                telemetry.praxisLiquidMaterialCandidateBlendBlock =
                    ActivePraxisLiquidMaterial
                            == PraxisLiquidMaterialCandidate::BlendBlock
                        ? 1U
                        : 0U;
                if (signTextReady && !gSignTextResolvedLogged.exchange(true, std::memory_order_acq_rel)) {
                    logger().info("NATIVE_LIQUID_SIGN_TEXT_RESOLVED material=sign_text");
                }
                if (!signTextReady && !gSignTextUnavailableLogged.exchange(true, std::memory_order_acq_rel)) {
                    logger().warn("NATIVE_LIQUID_SIGN_TEXT_UNAVAILABLE material=sign_text");
                }
                telemetry.praxisCompatTerrainTextureReady =
                    state.terrainTexture ? 1U : 0U;
                auto const usePraxisExactReplay =
                    ActiveNativeLiquidRenderPath == NativeLiquidRenderPath::PraxisCompat
                    && state.terrainTexture.has_value()
                    && exactReplayMaterialReady;
                std::vector<std::size_t> exactSections;
                std::vector<std::size_t> retainedSections;
                for (auto const section : nativeLiquidSections) {
                    auto const& compat = state.praxisCompatLiquidSections[section];
                    if (usePraxisExactReplay && compat && compat->ready()) {
                        exactSections.push_back(section);
                    } else {
                        retainedSections.push_back(section);
                    }
                }

                if (!exactSections.empty()) {
                    if (!gExactReplayR7Logged.exchange(true, std::memory_order_acq_rel)) {
                        auto const* vanilla = tryRenderMaterial(blendMaterial);
                        auto const* effective = exactReplayMaterial
                            ? tryRenderMaterial(*exactReplayMaterial) : nullptr;
                        logger().info(
                            "LHoloExactR7 path=PraxisExactReplay sections={} private={} "
                            "sourceDepthWrite={} effectiveDepthWrite={} "
                            "effectiveDepthTest={} blend={}",
                            exactSections.size(),
                            vanilla && effective && vanilla != effective ? 1 : 0,
                            vanilla ? static_cast<unsigned int>(
                                vanilla->depthStencilStateDescription->depthWriteMask
                            ) : 0U,
                            effective ? static_cast<unsigned int>(
                                effective->depthStencilStateDescription->depthWriteMask
                            ) : 0U,
                            effective && effective->depthStencilStateDescription->depthTestEnabled ? 1 : 0,
                            effective && effective->blendStateDescription->enableBlend ? 1 : 0
                        );
                    }
                    if (state.praxisCompatLiquidAggregateDirty
                        || state.praxisCompatLiquidAggregateOrder != exactSections) {
                        auto const aggregateStarted = std::chrono::steady_clock::now();
                        state.praxisCompatLiquidAggregate =
                            buildPraxisExactReplayAggregate(state, exactSections);
                        state.praxisCompatLiquidAggregateOrder = exactSections;
                        state.praxisCompatLiquidAggregateDirty = false;
                        ++telemetry.praxisCompatAggregateBuilds;
                        telemetry.praxisCompatReplayMicros +=
                            static_cast<std::uint64_t>(
                                std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now() - aggregateStarted
                                ).count()
                            );
                    }

                    auto submitExact = [&](PraxisCompatLiquidSectionData const& data) {
                        render::ScopedShaderColor shaderColorWhite{
                            renderContext.mScreenContext.currentShaderColor
                        };
                        telemetry.praxisCompatShaderColorWhite = 1;
                        auto const submitted = submitPraxisExactReplayImmediately(
                            renderContext.mScreenContext,
                            data,
                            *exactReplayMaterial,
                            *state.terrainTexture,
                            replayLocalCamera,
                            replaySortBudget
                        );
                        ++telemetry.praxisCompatImmediateSubmits;
                        ++telemetry.praxisCompatImmediateSubmitsPerFrame;
                        telemetry.praxisCompatVerticesReplayedPerFrame
                            += submitted.vertices;
                        telemetry.praxisCompatReplayMicros += submitted.replayMicros;
                        telemetry.praxisCompatSubmitMicros += submitted.submitMicros;
                        telemetry.praxisCompatFullNativeStreamsPreserved = 1;
                        telemetry.praxisCompatTextureRefSubmit = 1;
                        telemetry.praxisCompatTerrainTextureBound = 1;

                        if (!gPraxisLiquidMaterialParityLogged.exchange(
                                true,
                                std::memory_order_acq_rel
                            )) {
                            logger().info(
                                "PRAXIS_LIQUID_MATERIAL_PARITY candidate={} signTextReady={} blendMaterialReady={} textureRefSubmit=1 waterBaseVertexAlpha={} lavaBaseVertexAlpha={} projectionOpacityAppliedToDerivedColors=1 firstDerivedVertexAlpha={} depthStateChanged=0 submitPerFrame={}",
                                ActivePraxisLiquidMaterial
                                        == PraxisLiquidMaterialCandidate::BlendBlock
                                    ? "mMatBlendBlock"
                                    : "sign_text",
                                signTextReady ? 1 : 0,
                                blendMaterialReady ? 1 : 0,
                                PraxisWaterDerivedAlpha,
                                PraxisLavaDerivedAlpha,
                                unpackAbgr(data.derivedColors.front()).alpha,
                                telemetry.praxisCompatImmediateSubmitsPerFrame
                            );
                        }
                    };

                    if (state.praxisCompatLiquidAggregate
                        && state.praxisCompatLiquidAggregate->ready()) {
                        submitExact(*state.praxisCompatLiquidAggregate);
                    } else {
                        // Cross-section stream layouts can theoretically differ.
                        // Fall back to one bulk typed stream copy per section,
                        // never to per-vertex color/tex2/vertex re-emission.
                        for (auto const section : exactSections) {
                            submitExact(*state.praxisCompatLiquidSections[section]);
                        }
                    }
                }

                auto const retainedCandidate = retainedLiquidMaterial(signTextReady, blendMaterialReady);
                auto const* retainedMaterial = !retainedCandidate ? nullptr
                    : (*retainedCandidate == PraxisLiquidMaterialCandidate::SignText
                        ? &*signText : &projectedBlendMaterial);
                for (auto const section : retainedSections) {
                    auto const& mesh = state.nativeLiquidSectionMeshes[section];
                    if (!retainedMaterial || !mesh || !mesh->isValid()) continue;
                    mesh->renderMesh(
                        renderContext.mScreenContext,
                        *retainedMaterial,
                        *state.terrainTextureVariant,
                        0,
                        mesh->mVertexCount.get().value_or(0u),
                        emptyOffscreenCaptureDescription(),
                        nullptr
                    );
                    if (*retainedCandidate == PraxisLiquidMaterialCandidate::SignText) {
                        ++telemetry.nativeLiquidSignTextDraws;
                    } else {
                        ++telemetry.nativeLiquidLegacyMaterialDraws;
                    }
                    if (ActiveNativeLiquidRenderPath == NativeLiquidRenderPath::PraxisCompat) {
                        ++telemetry.praxisCompatRetainedFallbackDraws;
                    }
                }

                if (!exactSections.empty()
                    && !gPraxisExactReplayLogged.exchange(
                        true,
                        std::memory_order_acq_rel
                    )) {
                    logger().info(
                        "PRAXIS_EXACT_REPLAY path=PraxisExactReplay generationBeginFlag=1 tessellateFlag=0 layer=3 uvRemapped={} culled={} derivedColors={} fullNativeStreamsPreserved={} textureRefSubmit={} terrainTextureBound={} perVertexReemit={} doubleLiquidBuild={} shaderColorWhite={} submitPath=MeshHelpers::renderMeshImmediately(texture-refs) material={} submitPerFrame={} verticesReplayed={} replayMicros={} submitMicros={} retainedFallbackDraws={}",
                        telemetry.praxisCompatUvRemappedVertices,
                        telemetry.praxisCompatVerticesCulled,
                        telemetry.praxisCompatDerivedColorVertices,
                        telemetry.praxisCompatFullNativeStreamsPreserved,
                        telemetry.praxisCompatTextureRefSubmit,
                        telemetry.praxisCompatTerrainTextureBound,
                        telemetry.praxisCompatPerVertexReemit,
                        telemetry.praxisCompatDoubleLiquidBuildSections,
                        telemetry.praxisCompatShaderColorWhite,
                        ActivePraxisLiquidMaterial
                                == PraxisLiquidMaterialCandidate::BlendBlock
                            ? "mMatBlendBlock"
                            : "sign_text",
                        telemetry.praxisCompatImmediateSubmitsPerFrame,
                        telemetry.praxisCompatVerticesReplayedPerFrame,
                        telemetry.praxisCompatReplayMicros,
                        telemetry.praxisCompatSubmitMicros,
                        telemetry.praxisCompatRetainedFallbackDraws
                    );
                }
            }
        }
    }

    if (renderAlphaLayer) {
        // Mixed sections are submitted once with all visible glass/liquid
        // faces in stable back-to-front order. The other sections retain
        // the native Exact Replay and transparent GPU batching paths.
        std::vector<std::size_t> merged;
        for (std::size_t i=0; i<state.sections.size(); ++i)
            if (state.sections[i].renderVisible && glassLiquidMergedReady(state,i))
                merged.push_back(i);
        std::sort(merged.begin(),merged.end(),[&](std::size_t a,std::size_t b) {
            return distanceSquared(worldCenter(a)) > distanceSquared(worldCenter(b));
        });
        if (!merged.empty()) {
            if (auto* player=client.getLocalPlayer()) {
                ActorShaderManager::setupShaderParameters(
                    renderContext.mScreenContext,renderContext,*player,
                    mce::Color{1.0f,1.0f,1.0f,0.0f},1.0f,Brightness::MAX(),std::nullopt);
            }
            render::ScopedShaderColor shaderWhite{
                renderContext.mScreenContext.currentShaderColor};
            for (auto const i:merged) {
                auto& mesh=*state.sections[i].mixedGlassLiquid->mesh;
                mesh.renderMesh(renderContext.mScreenContext,projectedBlendMaterial,
                    *state.terrainTextureVariant,0,
                    mesh.mVertexCount.get().value_or(0u),
                    emptyOffscreenCaptureDescription(),nullptr);
            }
        }
    }
    // The ItemInHand/Entity materials used for ghost blocks drive their
    // diffuse lighting from TileLightColor in constant buffer CB0. When
    // looking down at the ground with no block entities in the view frustum
    // (especially in single-layer mode), CB0 retains stale or zeroed lighting
    // from selection outlines, turning the projection black. Explicitly
    // prime actor constants with full brightness (Brightness::MAX()) so
    // projection meshes stay consistently illuminated in all view angles.
    if (auto* player = client.getLocalPlayer()) {
        ActorShaderManager::setupShaderParameters(
            renderContext.mScreenContext,
            renderContext,
            *player,
            mce::Color{1.0f, 1.0f, 1.0f, 0.0f},
            1.0f,
            Brightness::MAX(),
            std::nullopt
        );
    }

    struct VisibleMesh {
        std::size_t bucket;
        std::size_t section;
    };
    auto sortBackToFront = [&](std::vector<VisibleMesh>& meshes) {
        // The old comparator recomputed section-to-camera distance for every
        // comparison, multiplied by four material buckets in ghost mode.
        // Keep exact draw ordering but reuse one distance per source section.
        sortProjectionDrawsByCachedDistance(
            meshes, state.sections.size(),
            [&](std::size_t section) { return distanceSquared(worldCenter(section)); }
        );
    };
    auto const isBlendRenderMaterial = [&](mce::MaterialPtr const& material) {
        return material.mRenderMaterialInfoPtr.get()
            == blendMaterial.mRenderMaterialInfoPtr.get()
            || (state.glassPrivateBlendMaterial
                && material.mRenderMaterialInfoPtr.get()
                    == state.glassPrivateBlendMaterial->mRenderMaterialInfoPtr.get());
    };
    auto submitRetainedMesh = [&](std::size_t section, std::size_t bucket,
                                  mce::MaterialPtr const& material, bool isBlend) {
        if (bucket == static_cast<std::size_t>(RenderBucket::Blend)
            && glassLiquidMergedReady(state,section)) return;
        // Draw records are hints, never authority to dereference a mesh.
        if (section >= state.sections.size()
            || bucket >= static_cast<std::size_t>(RenderBucket::Count)) return;
        auto const& resident = state.sections[section].meshes[bucket];
        if (!resident || !resident->isValid()) return;
        auto& mesh = *resident;
        mesh.renderMesh(
            renderContext.mScreenContext, material, *state.terrainTextureVariant,
            0, mesh.mVertexCount.get().value_or(0u),
            emptyOffscreenCaptureDescription(), nullptr
        );
        ++state.glassR3RetainedDrawCalls;
        if (isBlend) ++state.glassR3BlendDrawCalls;
    };
    auto renderMeshes = [&](auto const& meshes, mce::MaterialPtr const& material) {
        if (!materialExists(material)) return;
        auto const blend = isBlendRenderMaterial(material);
        for (auto const& visible : meshes)
            submitRetainedMesh(visible.section, visible.bucket, material, blend);
    };
    // Opaque, alpha-test and one-sided buckets are already cached as section
    // IDs; avoid allocating three temporary vectors on every opaque callback.
    auto renderBucket = [&](std::size_t bucket, mce::MaterialPtr const& material) {
        if (!materialExists(material)) return;
        auto const blend = isBlendRenderMaterial(material);
        for (auto const section : state.drawCache.lists[bucket])
            submitRetainedMesh(section, bucket, material, blend);
    };
    // MarmieQi 26.51.4/26.51.5 CPU draw-record cache, integrated with the
    // Praxis glass path. Do not cache or touch GPU resource ownership.
    auto const eye=ProjectionDrawPosition{
        camera.x-static_cast<float>(renderOrigin.x),
        camera.y-static_cast<float>(renderOrigin.y),
        camera.z-static_cast<float>(renderOrigin.z)};
    state.drawCache.prepare(
        state.activationGeneration,state.meshUploadRevision,
        state.visibilityRevision,state.sections.size(),eye,
        [&](std::size_t i) {
            ProjectionDrawRecord record;
            record.section=i;
            auto const& section=state.sections[i];
            record.center={section.center.x,section.center.y,section.center.z};
            for(std::size_t bucket=0;bucket<static_cast<std::size_t>(RenderBucket::Count);++bucket) {
                auto const& mesh=section.meshes[bucket];
                if(mesh && mesh->isValid())
                    record.slots|=static_cast<std::uint16_t>(1u<<bucket);
            }
            // The correction/placeholder slots already exist in the draw
            // cache, but were not populated. Reuse their visibility-aware
            // section lists instead of scanning four entire mesh arrays
            // on every translucent render callback.
            auto markOverlay = [&](auto const& meshes, ProjectionDrawSlot slot) {
                if(i<meshes.size() && meshes[i] && meshes[i]->isValid())
                    record.slots |= projectionDrawBit(slot);
            };
            // The Liquid draw slot is already distance-sorted by the draw
            // cache. Retain the same per-section cell-count guard as the
            // previous uncached proxy collector.
            if (i < state.liquidProxySectionCellCounts.size())
                markOverlay(state.liquidProxySectionMeshes,ProjectionDrawSlot::Liquid);
            markOverlay(state.blockEntityPlaceholderSectionMeshes,ProjectionDrawSlot::Placeholder);
            markOverlay(state.warningFillSectionMeshes,ProjectionDrawSlot::MissingFill);
            markOverlay(state.correctionOutlineSectionMeshes,ProjectionDrawSlot::MissingOutline);
            markOverlay(state.wrongFillSectionMeshes,ProjectionDrawSlot::WrongFill);
            markOverlay(state.wrongOutlineSectionMeshes,ProjectionDrawSlot::WrongOutline);
            return record;
        },[&](std::size_t i) {
            return i<state.sections.size() && state.sections[i].renderVisible;
        });
    auto collectBucket = [&](std::size_t bucket) {
        std::vector<VisibleMesh> result;
        if(bucket==static_cast<std::size_t>(RenderBucket::Blend)) {
            result.reserve(state.drawCache.transparentTerrain.size());
            for(auto const& draw:state.drawCache.transparentTerrain)
                result.push_back({bucket,draw.section});
        } else {
            auto const& indices=state.drawCache.lists.at(bucket);
            result.reserve(indices.size());
            for(auto const index:indices)result.push_back({bucket,index});
        }
        return result;
    };

    auto const opaqueBucket = static_cast<std::size_t>(RenderBucket::Opaque);
    auto const alphaBucket = static_cast<std::size_t>(RenderBucket::Alpha);
    auto const alphaOneSidedBucket = static_cast<std::size_t>(RenderBucket::AlphaOneSided);
    auto const blendBucket = static_cast<std::size_t>(RenderBucket::Blend);

    auto prepareSortedBlendMeshes = [&] {
        glm::vec3 const localCamera{
            camera.x - static_cast<float>(renderOrigin.x),
            camera.y - static_cast<float>(renderOrigin.y),
            camera.z - static_cast<float>(renderOrigin.z)
        };
        auto const cameraSortKey = transparentSortKey(localCamera);
        auto bufferService = renderContext.mScreenContext.tessellator.mBufferResourceService.lock();
        // No visible blend terrain: avoid scanning every section on every
        // alpha render pass (the common case for large opaque schematics).
        auto const& visibleBlend = state.drawCache.transparentTerrain;
        if (!cameraSortKey || !bufferService || visibleBlend.empty()) return;
        constexpr std::size_t kMaxResortsPerFrame = 4;
        auto const started = std::chrono::steady_clock::now();
        std::size_t resorts{};
        std::size_t validBlendMeshes{};
        std::size_t unsupportedBlendMeshes{};
        std::size_t staleBlendMeshes{};
        std::size_t changedBlendMeshes{};
        std::size_t unchangedBlendMeshes{};
        std::size_t revisionChurn{};
        if (!state.blendSourceScanValid
            || state.blendSourceScanActivation != state.activationGeneration
            || state.blendSourceScanMeshRevision != state.meshUploadRevision
            || state.blendSourceScanSectionCount != state.sections.size()) {
            state.blendSourceCount = 0;
            state.blendSourceVertices = 0;
            for (auto const& sectionState : state.sections) {
                if (!sectionState.blendSource) continue;
                ++state.blendSourceCount;
                state.blendSourceVertices += sectionState.blendSource->mPositions.get().size();
            }
            state.blendSourceScanActivation = state.activationGeneration;
            state.blendSourceScanMeshRevision = state.meshUploadRevision;
            state.blendSourceScanSectionCount = state.sections.size();
            state.blendSourceScanValid = true;
        }
        auto const originalCacheOccupancy = state.blendSourceCount;
        auto const originalCacheVertices = state.blendSourceVertices;
        for (std::size_t checked = 0; checked < visibleBlend.size(); ++checked) {
            if (resorts >= kMaxResortsPerFrame
                || std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(1)) break;
            auto const section = visibleBlend[
                state.blendSortCursor++ % visibleBlend.size()].section;
            auto& sectionState = state.sections[section];
            if(!sectionState.renderVisible) continue;
            if (sectionState.requestedRevision != sectionState.uploadedRevision) {
                ++revisionChurn;
                ++state.glassR3RevisionChurn;
            }
            if (sectionState.blendSortUnsupported) {
                ++unsupportedBlendMeshes;
                ++state.glassR3UnsupportedLayoutObservations;
            }
            if (sectionState.blendSortUnsupported || (sectionState.blendSortKeyValid
                && sectionState.blendSortKey == *cameraSortKey)) continue;
            auto& mesh = sectionState.meshes[blendBucket];
            if (!mesh || !mesh->isValid()) continue;
            ++validBlendMeshes;
            ++staleBlendMeshes;
            ++resorts;
            ++state.glassR4SortAttempts;
            try {
                auto const* originalSource = sectionState.blendSource.get();
                if (!originalSource || originalSource->mPositions.get().empty()) {
                    // A GPU-resident Mesh is still drawable, so retain it and
                    // fail closed when its independent CPU source is missing.
                    sectionState.blendSortUnsupported = true;
                    ++state.glassR4SortSourceUnavailable;
                    ++state.glassR3UnsupportedLayoutObservations;
                    if (!gTransparentQuadSortSourceFailureLogged.exchange(
                            true, std::memory_order_acq_rel
                        )) {
                        logger().warn(
                            "TRANSPARENT_PRIMITIVE_SORT skipped blend mesh without original CPU source section={}",
                            section
                        );
                    }
                    continue;
                }
                // Always start from the immutable original. Sorting the
                // current GPU mesh would make camera reversal non-reversible,
                // and its mMeshData may already have been consumed by upload.
                // Compute order from immutable source before cloning any
                // vertex streams. A new camera quantization cell often has
                // the *same* quad order: keep the current GPU buffer.
                auto order = transparentMeshPrimitiveOrder(*originalSource, localCamera);
                if (!order) {
                    sectionState.blendSortUnsupported = true;
                    ++state.glassR4SortInvalid;
                    continue;
                }
                auto const sameOrder = transparentSortOrderMatchesGpu(
                    sectionState.blendSortOrder, *order);
                if (sameOrder) {
                    sectionState.blendSortKey = *cameraSortKey;
                    sectionState.blendSortKeyValid = true;
                    continue;
                }
                auto sortedData = cloneNativeMeshData(*originalSource);
                auto const vertexCount = sortedData->mPositions.get().size();
                auto const result = sortTransparentMeshDataBackToFront(*sortedData, *order);
                if (result == TransparentMeshSortResult::Invalid) {
                    // A new upload clears this flag. Do not destroy/rebuild an
                    // unknown engine layout and do not retry it every frame.
                    sectionState.blendSortUnsupported = true;
                    ++unsupportedBlendMeshes;
                    ++state.glassR3SortInvalid;
                    ++state.glassR3UnsupportedLayoutObservations;
                    ++state.glassR4SortInvalid;
                    if (!gTransparentQuadSortFailureLogged.exchange(true, std::memory_order_acq_rel)) {
                        logger().warn(
                            "TRANSPARENT_PRIMITIVE_SORT skipped incompatible blend mesh layout "
                            "reason={} section={} positions={} indices={} normals={} tangents={} colors={} boneIds={} "
                            "uv0={} uv1={} uv2={} pbr={} mers={} geoType={}",
                            transparentMeshLayoutIssue(*sortedData),
                            section,
                            sortedData->mPositions.get().size(),
                            sortedData->mIndices.get().size(),
                            sortedData->mNormals.get().size(),
                            sortedData->mTangents.get().size(),
                            sortedData->mColors.get().size(),
                            sortedData->mBoneId0s.get().size(),
                            sortedData->mTextureUVs[0].get().size(),
                            sortedData->mTextureUVs[1].get().size(),
                            sortedData->mTextureUVs[2].get().size(),
                            sortedData->mPBRTextureIndices.get().size(),
                            sortedData->mMERS.get().size(),
                            sortedData->mGeoType.get().size()
                        );
                    }
                    continue;
                }
                // Even an identity order needs a replacement: the currently
                // published GPU mesh may still carry a previous camera's
                // order. Rebuilding from originalSource restores identity.
                auto replacement = std::make_unique<mce::Mesh>(
                    bufferService, std::move(*sortedData), false, "LHoloBlendCameraSorted");
                if (!replacement->isValid()) {
                    ++state.glassR4SortUploadFailures;
                    if (!gTransparentQuadSortFailureLogged.exchange(true, std::memory_order_acq_rel)) {
                        logger().warn("TRANSPARENT_PRIMITIVE_SORT upload failed; retaining previous blend mesh");
                    }
                    continue;
                }
                mesh = std::move(replacement);
                ++sectionState.blendSortUploadGeneration;
                ++state.glassR4SortReplacements;
                if (result == TransparentMeshSortResult::Changed) {
                    ++changedBlendMeshes;
                    ++state.glassR3SortChanged;
                    if (!gTransparentQuadSortLogged.exchange(true, std::memory_order_acq_rel)) {
                        logger().info("TRANSPARENT_PRIMITIVE_SORT enabled=1 quantum=0.25 budget=4/1ms firstSection={} vertices={}",
                            section, vertexCount);
                    }
                } else {
                    ++unchangedBlendMeshes;
                    ++state.glassR4SortIdentityRestores;
                }
                // Commit the ordering only after GPU upload succeeds.
                // Identity order needs no extra stored vector.
                if (result == TransparentMeshSortResult::Unchanged)
                    sectionState.blendSortOrder.clear();
                else
                    sectionState.blendSortOrder = std::move(*order);
                sectionState.blendSortKey = *cameraSortKey;
                sectionState.blendSortKeyValid = true;
            } catch (std::exception const& exception) {
                ++state.glassR4SortUploadFailures;
                app::reportNativeCallbackFailure("transparent primitive sort", exception.what());
            } catch (...) {
                ++state.glassR4SortUploadFailures;
                app::reportNativeCallbackFailure("transparent primitive sort", "unknown C++ exception");
            }
        }

        auto const nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()
        ).count();
        auto lastMs = gTransparentSortLastDiagnosticMs.load(std::memory_order_acquire);
        if ((unsupportedBlendMeshes != 0 || staleBlendMeshes != 0 || revisionChurn != 0)
            && nowMs - lastMs >= 2000
            && gTransparentSortLastDiagnosticMs.compare_exchange_strong(
                lastMs, nowMs, std::memory_order_acq_rel
            )) {
            auto* material = tryRenderMaterial(blendMaterial);
            auto const* info = blendMaterial.mRenderMaterialInfoPtr.get();
            auto const blendEnabled = material && material->blendStateDescription->enableBlend;
            auto const depthTestEnabled = material
                && material->depthStencilStateDescription->depthTestEnabled;
            auto const depthWriteMask = material
                ? static_cast<unsigned int>(material->depthStencilStateDescription->depthWriteMask)
                : 0U;
            logger().info(
                "TRANSPARENT_PRIMITIVE_SORT_SUMMARY sections={} valid={} stale={} changed={} "
                "unchanged={} unsupported={} revisionChurn={} cursor={} budget=4/1ms "
                "material={} blend={} depthTest={} depthWriteMask={}",
                state.sections.size(),
                validBlendMeshes,
                staleBlendMeshes,
                changedBlendMeshes,
                unchangedBlendMeshes,
                unsupportedBlendMeshes,
                revisionChurn,
                state.blendSortCursor,
                info ? info->mHashedName->getString() : std::string{"<unresolved>"},
                blendEnabled ? 1 : 0,
                depthTestEnabled ? 1 : 0,
                depthWriteMask
            );
        }
        if (state.glassR4LastDiagnosticMs == 0
            || nowMs - state.glassR4LastDiagnosticMs >= 4000) {
            state.glassR4LastDiagnosticMs = static_cast<std::uint64_t>(nowMs);
            logger().info(
                "LHoloGlassR4 R4_BUILT/active=1 originalCacheOccupancy={}/{} originalCacheVertices={} "
                "sortAttempts={} sortReplacements={} identityRestores={} uploadFailures={} "
                "sourceUnavailable={} sortInvalid={} budget=4/1ms",
                originalCacheOccupancy,
                state.sections.size(),
                originalCacheVertices,
                state.glassR4SortAttempts,
                state.glassR4SortReplacements,
                state.glassR4SortIdentityRestores,
                state.glassR4SortUploadFailures,
                state.glassR4SortSourceUnavailable,
                state.glassR4SortInvalid
            );
            state.glassR4SortAttempts = 0;
            state.glassR4SortReplacements = 0;
            state.glassR4SortIdentityRestores = 0;
            state.glassR4SortUploadFailures = 0;
            state.glassR4SortSourceUnavailable = 0;
            state.glassR4SortInvalid = 0;
        }
    };

    auto renderBatchedBlend = [&](std::vector<VisibleMesh> const& visible,
                                  mce::MaterialPtr const& material) {
        if(!materialExists(material))return;
        auto& cache=state.transparentDrawBatches;
        if(visible.size()<2 || visible.size()>4096) {
            cache.clear();
            renderMeshes(visible,material);
            return;
        }
        cache.observe(visible,state.activationGeneration,
            state.meshUploadRevision,state.visibilityRevision);
        // A newly uploaded camera-sort buffer changes only its own group.
        // Compare monotonic GPU upload generations, not sampled camera hashes.
        for(std::size_t groupIndex=0;groupIndex<cache.groups.size();++groupIndex) {
            auto& group=cache.groups[groupIndex];
            if(!group.mesh)continue;
            auto const first=cache.groupStart(groupIndex);
            auto const last=cache.groupEnd(groupIndex);
            bool current=group.sortGenerations.size()==last-first;
            for(auto i=first;i<last && current;++i)
                current=cache.visible[i]<state.sections.size()
                    && state.sections[cache.visible[i]].blendSortUploadGeneration
                        ==group.sortGenerations[i-first];
            if(!current) {
                cache.retire(groupIndex);
                group.unsupported=false;
                cache.lastChange=std::chrono::steady_clock::now();
            }
        }
        // Build at most one bounded GPU group per stationary frame; incomplete
        // groups keep drawing their original section meshes without flicker.
        if(cache.readyToBuild()
            && cache.storedVertices<kTransparentBatchMaxResidentVertices) {
            auto service=renderContext.mScreenContext.tessellator.mBufferResourceService.lock();
            if(service) {
                for(std::size_t groupIndex=0;groupIndex<cache.groups.size();++groupIndex) {
                    auto& group=cache.groups[groupIndex];
                    if(group.mesh || group.unsupported)continue;
                    auto const first=cache.groupStart(groupIndex);
                    auto const last=cache.groupEnd(groupIndex);
                    if(last-first<2){group.unsupported=true;continue;}
                    try {
                        std::size_t vertices{};
                        auto mesh=buildTransparentDrawBatch(state,
                            std::span<std::size_t const>{cache.visible.data()+first,last-first},
                            service,vertices);
                        if(!mesh || vertices>kTransparentBatchMaxResidentVertices-cache.storedVertices) {
                            group.unsupported=true;
                            continue;
                        }
                        group.sortGenerations.reserve(last-first);
                        for(auto i=first;i<last;++i)
                            group.sortGenerations.push_back(
                                state.sections[cache.visible[i]].blendSortUploadGeneration);
                        group.vertexCount=vertices;
                        group.mesh=std::move(mesh);
                        cache.storedVertices+=vertices;
                        break;
                    } catch(std::exception const& e) {
                        group.unsupported=true;
                        app::reportNativeCallbackFailure("transparent GPU draw batching",e.what());
                    } catch(...) {
                        group.unsupported=true;
                        app::reportNativeCallbackFailure("transparent GPU draw batching",
                            "unknown native exception");
                    }
                }
            }
        }
        auto const blend=isBlendRenderMaterial(material);
        for(std::size_t groupIndex=0;groupIndex<cache.groups.size();++groupIndex) {
            auto const& group=cache.groups[groupIndex];
            if(group.mesh && group.mesh->isValid()
                && group.mesh->mVertexCount.get().value_or(0u)>0) {
                group.mesh->renderMesh(
                    renderContext.mScreenContext,material,*state.terrainTextureVariant,
                    0,group.mesh->mVertexCount.get().value_or(0u),
                    emptyOffscreenCaptureDescription(),nullptr);
                ++state.glassR3RetainedDrawCalls;
                if(blend)++state.glassR3BlendDrawCalls;
            } else {
                for(auto i=cache.groupStart(groupIndex);i<cache.groupEnd(groupIndex);++i)
                    submitRetainedMesh(cache.visible[i],blendBucket,material,blend);
            }
        }
    };
    // R6 fallback hulls and R7 Exact Replay use the same R5 material owner.
    if (structureOpacity >= 0.999f) {
        if (!renderAlphaLayer) {
        // The opaque callback never submits transparent meshes. Delaying
        // blend list allocation and sorting until the alpha callback also
        // avoids needless work for models with no Blend bucket at all.
        // Render cached section IDs directly with no per-frame vector copies.

        // Biome-tinted blocks (leaves, grass tops) carry their color in vertex
        // data, but the plain block materials' shaders have no COLOR input on
        // 26.40, which rendered leaves as the raw grayscale texture (white).
        // The engine's Colored block materials read COLOR0 and keep the tint;
        // fall back to the plain ones if unavailable.
        auto const& opaqueMaterial = materialExists(itemRenderer.mMatOpaqueBlockColor.get())
            ? itemRenderer.mMatOpaqueBlockColor.get()
            : itemRenderer.mMatOpaqueBlock.get();
        auto const& alphaMaterial = materialExists(itemRenderer.mMatAlphaColoredBlock.get())
            ? itemRenderer.mMatAlphaColoredBlock.get()
            : itemRenderer.mMatAlphaBlock.get();
        auto const& alphaOneSidedMaterial = materialExists(itemRenderer.mMatAlphaOneSidedColoredBlock.get())
            ? itemRenderer.mMatAlphaOneSidedColoredBlock.get()
            : itemRenderer.mMatAlphaOneSidedBlock.get();
            renderBucket(opaqueBucket,
                materialExists(opaqueMaterial) ? opaqueMaterial : blendMaterial);
            renderBucket(alphaBucket,
                materialExists(alphaMaterial) ? alphaMaterial : blendMaterial);
            renderBucket(alphaOneSidedBucket,
                materialExists(alphaOneSidedMaterial)
                    ? alphaOneSidedMaterial
                    : (materialExists(alphaMaterial) ? alphaMaterial : blendMaterial));
        } else {
            auto transparentMeshes = collectBucket(blendBucket);
            std::erase_if(transparentMeshes,[&](VisibleMesh const& mesh) {
                return glassLiquidMergedReady(state,mesh.section);
            });
            sortBackToFront(transparentMeshes);
            prepareSortedBlendMeshes();
            renderBatchedBlend(transparentMeshes, projectedBlendMaterial);
        }
    } else if (renderAlphaLayer) {
        // In ghost-opacity mode all terrain buckets are blended. The exact
        // back-to-front section/bucket order is unchanged until mesh,
        // visibility or camera position changes. Cache it across frames.
        auto const& transparentMeshes = state.drawCache.ghostTerrainOrder(
            [&](std::size_t section) { return distanceSquared(worldCenter(section)); });
        prepareSortedBlendMeshes();
        renderMeshes(transparentMeshes, projectedBlendMaterial);
    }

    // Textured liquid hulls travel the proven glass path: blend-block material
    // plus the terrain atlas, sorted back to front by section.
    if (renderAlphaLayer) {
        // Keep fallback liquid proxies on the same conservative visibility
        // path as native liquids and ordinary section meshes. Off-screen GPU
        // meshes remain cached and are drawn again when the camera returns.
        // Already visibility-filtered and back-to-front sorted in prepare().
        // No per-frame full section scan, heap allocation, or redundant sort.
        auto const& liquidSections = state.drawCache.lists[
            static_cast<std::size_t>(ProjectionDrawSlot::Liquid)];
        if (!liquidSections.empty()
            && !gLiquidProxyR6Logged.exchange(true, std::memory_order_acq_rel)) {
            auto const* source = tryRenderMaterial(blendMaterial);
            auto const* effective = tryRenderMaterial(projectedBlendMaterial);
            logger().info(
                "LHoloLiquidR6 fallbackProxySections={} projectionPrivate={} "
                "sourceDepthWrite={} effectiveDepthWrite={} effectiveDepthTest={} blend={}",
                liquidSections.size(),
                source && effective && source != effective ? 1 : 0,
                source ? static_cast<unsigned int>(
                    source->depthStencilStateDescription->depthWriteMask
                ) : 0U,
                effective ? static_cast<unsigned int>(
                    effective->depthStencilStateDescription->depthWriteMask
                ) : 0U,
                effective && effective->depthStencilStateDescription->depthTestEnabled ? 1 : 0,
                effective && effective->blendStateDescription->enableBlend ? 1 : 0
            );
        }
        for (auto const liquidSection : liquidSections) {
            auto& mesh = *state.liquidProxySectionMeshes[liquidSection];
            mesh.renderMesh(
                renderContext.mScreenContext,
                projectedBlendMaterial,
                *state.terrainTextureVariant,
                0,
                mesh.mVertexCount.get().value_or(0u),
                emptyOffscreenCaptureDescription(),
                nullptr
            );
            state.nativeLiquidTelemetry.liquidProxyDrawCells
                += state.liquidProxySectionCellCounts[liquidSection];
        }

        // Textured placeholder hulls for block-entity blocks.
        // Draw only the visible, valid placeholder section IDs populated by
        // the same cache on mesh upload and visibility revision.
        for (auto const i : state.drawCache.lists[
                 static_cast<std::size_t>(ProjectionDrawSlot::Placeholder)]) {
            if (i >= state.blockEntityPlaceholderSectionMeshes.size()
                || i >= state.sections.size() || !state.sections[i].renderVisible) continue;
            auto const& placeholder=state.blockEntityPlaceholderSectionMeshes[i];
            if (!placeholder || !placeholder->isValid()) continue;
            placeholder->renderMesh(
                renderContext.mScreenContext,
                projectedBlendMaterial,
                *state.terrainTextureVariant,
                0,
                placeholder->mVertexCount.get().value_or(0u),
                emptyOffscreenCaptureDescription(),
                nullptr
            );
        }
    }

    // R11's optional animated bubble effect is only submitted when the
    // projection alpha pass is visible. Never let an effect error reset a
    // working schematic or its accepted waterlogged geometry.
    if (renderAlphaLayer) {
        try {
            submitAnimatedBubbleOverlay(
                state, renderContext, renderOrigin, camera,
                structureOpacity, projectedBlendMaterial
            );
        } catch (std::exception const& exception) {
            if (!gAnimatedBubbleR11FailureLogged.exchange(
                    true, std::memory_order_acq_rel))
                logger().warn("LHoloBubbleR11 failed: {}", exception.what());
        } catch (...) {
            if (!gAnimatedBubbleR11FailureLogged.exchange(
                    true, std::memory_order_acq_rel))
                logger().warn("LHoloBubbleR11 failed with unknown exception");
        }
    }
    if (!renderAlphaLayer) return;
    // Build at most one correction batch after uploads settle. Original
    // individual GPU meshes remain the authoritative fallback at all times.
    if (auto service = renderContext.mScreenContext.tessellator.mBufferResourceService.lock()) {
        if (state.correctionDrawBatches.buildNext(service)
            && state.correctionDrawBatches.builtGroups() % 4 == 0) {
            logger().info("LHolo correction GPU batches built={} groupSize=32",
                state.correctionDrawBatches.builtGroups());
        }
    }

    auto* levelRenderer = client.getLevelRenderer();
    auto* levelRendererPlayer = levelRenderer
        ? levelRenderer->mLevelRendererPlayer.get()
        : nullptr;
    auto const* nativeOutline=render::selectionOutlineMaterial(levelRenderer);
    auto const& outlineMaterial=nativeOutline
        ? *nativeOutline : itemRenderer.mMatBlendBlock.get();
    auto const overlayTexture = render::resolveWhiteTextureVariant(levelRenderer);
    // The enclosing blue bounds are drawn once as a world-space
    // BoundsWireframe by ProjectionRenderFrame. They also remain visible when
    // every native region is OFF (there are no section meshes in that case).
    (void)structureBoundsEnabled;
    auto const& warningMaterial = levelRendererPlayer
        ? levelRendererPlayer->selectionBlockEntityOverlayColorMaterial.get()
        : itemRenderer.mMatBlendBlockNoColor.get();
    // Preserve per-vertex correction colors independent of previously
    // submitted bounding-box shader tints. Restore the native shader state
    // even if a draw fails on shutdown/reload.
    render::ScopedShaderColor correctionColor{renderContext.mScreenContext.currentShaderColor};
    // seeThroughMeshes is passed per call so the "missing" correction meshes stay
    // depth-tested while only the "wrong" ones honor the X-ray toggle.
    auto renderOverlayMeshes = [&] (
        std::vector<std::unique_ptr<mce::Mesh>> const& meshes,
        mce::MaterialPtr const& material,
        bool seeThroughMeshes,
        ProjectionDrawSlot drawSlot,
        bool matchMeshPrimitive = false
    ) {
        if (!materialExists(material)) return;
        auto const started = std::chrono::steady_clock::now();
        ScopedNoDepthTest seeThrough(material, seeThroughMeshes);
        // A correction pass uses one material. Save its primitive mode once
        // instead of constructing a restoration scope for each GPU mesh.
        auto* renderMaterial = matchMeshPrimitive ? tryRenderMaterial(material) : nullptr;
        auto const originalPrimitive = renderMaterial
            ? renderMaterial->mPrimitiveMode : mce::PrimitiveMode{};
        app::ScopeExit restorePrimitive{[&]() noexcept {
            if (renderMaterial) renderMaterial->mPrimitiveMode = originalPrimitive;
        }};
        std::uint64_t drawCount{};
        std::uint64_t batchedDraws{};
        auto const& visibleSections = state.drawCache.lists[
            static_cast<std::size_t>(drawSlot)];
        auto const batchKind = drawSlot == ProjectionDrawSlot::MissingFill
            ? ProjectionCorrectionBatchCache::MissingFill
            : ProjectionCorrectionBatchCache::MissingOutline;
        bool const supportsBatch = drawSlot == ProjectionDrawSlot::MissingFill
            || drawSlot == ProjectionDrawSlot::MissingOutline;
        std::size_t lastBatchedGroup = std::numeric_limits<std::size_t>::max();
        for (auto const i : visibleSections) {
            if (i >= meshes.size() || i >= state.sections.size()
                || !state.sections[i].renderVisible) continue;
            auto const group = i / kCorrectionBatchSize;
            if (supportsBatch && group == lastBatchedGroup) continue;
            mce::Mesh const* selected = nullptr;
            // Every source section in a ready GPU batch has its original
            // geometry. If even one of its sections is visible, submit the
            // whole group once: the GPU clips off-frustum primitives. This
            // avoids Phase20's all-visible condition that left most groups
            // unbatched near frustum edges. This is safe because renderVisible
            // comes solely from conservative view-frustum classification.
            // The loop itself iterates only visible, valid draw-list members.
            if (supportsBatch) {
                // Avoid processing dozens of invisible source sections when
                // only one or two member meshes intersect the frustum.
                // Draw-list section IDs are sorted; a tiny binary search is
                // cheaper than speculative GPU vertex work at view edges.
                auto const first = group * kCorrectionBatchSize;
                auto const start = std::lower_bound(
                    visibleSections.begin(), visibleSections.end(), first);
                auto const stop = std::lower_bound(
                    start, visibleSections.end(), first + kCorrectionBatchSize);
                auto const visibleCount = static_cast<std::size_t>(stop - start);
                if (visibleCount >= kCorrectionBatchMinVisibleMeshes) {
                    auto const* batch = state.correctionDrawBatches.readyMesh(
                    i, batchKind, state.sections.size());
                    if (batch && batch->isValid()
                    && (!matchMeshPrimitive || renderMaterial
                        || batch->mPrimitiveMode == mce::PrimitiveMode::LineList)) {
                        selected = batch;
                        ++batchedDraws;
                        lastBatchedGroup = group;
                    }
                }
            }
            if (!selected) {
                // A group with missing CPU source, invalidated
                // upload or unsupported topology uses its ORIGINAL GPU mesh.
                auto const& overlay = meshes[i];
                if (!overlay || !overlay->isValid()) continue;
                selected = overlay.get();
                if (matchMeshPrimitive && !renderMaterial
                    && selected->mPrimitiveMode != mce::PrimitiveMode::LineList) continue;
            }
            if (renderMaterial) renderMaterial->mPrimitiveMode = selected->mPrimitiveMode;
            selected->renderMesh(
                renderContext.mScreenContext, material, overlayTexture, 0,
                selected->mVertexCount.get().value_or(0u),
                emptyOffscreenCaptureDescription(), nullptr
            );
            ++drawCount;
        }
        if (drawCount) {
            auto const elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - started).count();
            correctionSubmitTiming().record(
                drawSlot == ProjectionDrawSlot::MissingOutline
                    || drawSlot == ProjectionDrawSlot::WrongOutline,
                static_cast<std::uint64_t>(elapsed), drawCount, batchedDraws);
        }
    };

    struct MaterialStateRestore {
        mce::RenderMaterial* material{};
        std::optional<mce::BlendStateDescription> blend;
        std::optional<mce::DepthWriteMask> depthWriteMask;
        mce::PrimitiveMode primitive{};
        float depthBias{};
        float slopeBias{};
        bool restorePrimitive{};
        ~MaterialStateRestore() {
            if (!material || !blend) return;
            material->blendStateDescription.get() = *blend;
            if (depthWriteMask) material->depthStencilStateDescription.get().depthWriteMask = *depthWriteMask;
            material->mDepthBias = depthBias;
            material->mSlopeScaledDepthBias = slopeBias;
            if (restorePrimitive) material->mPrimitiveMode = primitive;
        }
    };

    if (static_cast<bool>(itemRenderer.mIsDeferredEnabled)) {
        // Vibrant Visuals: reuse the colored outline shader for the hull and
        // restore every temporary material field immediately after submission.
        auto* renderMaterial = tryRenderMaterial(outlineMaterial);
        MaterialStateRestore restore;
        auto* blendRenderMaterial = tryRenderMaterial(blendMaterial);
        if (renderMaterial && blendRenderMaterial) {
            restore.material = renderMaterial;
            restore.blend = renderMaterial->blendStateDescription.get();
            restore.primitive = renderMaterial->mPrimitiveMode;
            restore.depthBias = renderMaterial->mDepthBias;
            restore.slopeBias = renderMaterial->mSlopeScaledDepthBias;
            restore.restorePrimitive = true;
            auto& depthState = renderMaterial->depthStencilStateDescription.get();
            restore.depthWriteMask = depthState.depthWriteMask;
            depthState.depthWriteMask = static_cast<mce::DepthWriteMask>(0);
            renderMaterial->mPrimitiveMode = mce::PrimitiveMode::QuadList;
            renderMaterial->blendStateDescription.get()
                = blendRenderMaterial->blendStateDescription.get();
            renderMaterial->mDepthBias = 100.0f;
            renderMaterial->mSlopeScaledDepthBias = 15.0f;
            render::ScopedShaderColor fillColor{renderContext.mScreenContext.currentShaderColor,
                mce::Color{1.f, 1.f, 1.f, std::clamp(state.cachedCorrectionFillOpacity, 0.f, 1.f)}};
            renderOverlayMeshes(state.warningFillSectionMeshes, outlineMaterial, missingSeeThrough, ProjectionDrawSlot::MissingFill);
            renderOverlayMeshes(state.wrongFillSectionMeshes, outlineMaterial, correctionSeeThrough, ProjectionDrawSlot::WrongFill);
        }
    } else if (materialExists(warningMaterial)) {
        // Vanilla selection overlay has the required depth bias. Temporarily
        // borrow SourceAlpha/OneMinusSourceAlpha from blend-block material.
        auto* renderMaterial = levelRenderer ? tryRenderMaterial(warningMaterial) : nullptr;
        MaterialStateRestore restore;
        auto* blendRenderMaterial = tryRenderMaterial(blendMaterial);
        if (renderMaterial && blendRenderMaterial) {
            restore.material = renderMaterial;
            restore.blend = renderMaterial->blendStateDescription.get();
            restore.depthBias = renderMaterial->mDepthBias;
            restore.slopeBias = renderMaterial->mSlopeScaledDepthBias;
            renderMaterial->blendStateDescription.get()
                = blendRenderMaterial->blendStateDescription.get();
            renderMaterial->mDepthBias = 100.0f;
            renderMaterial->mSlopeScaledDepthBias = 15.0f;
        }
        renderOverlayMeshes(state.warningFillSectionMeshes, warningMaterial, missingSeeThrough, ProjectionDrawSlot::MissingFill);
        renderOverlayMeshes(state.wrongFillSectionMeshes, warningMaterial, correctionSeeThrough, ProjectionDrawSlot::WrongFill);
    }
    if (materialExists(outlineMaterial)) {
        renderOverlayMeshes(state.correctionOutlineSectionMeshes, outlineMaterial, missingSeeThrough, ProjectionDrawSlot::MissingOutline, true);
        renderOverlayMeshes(state.wrongOutlineSectionMeshes, outlineMaterial, correctionSeeThrough, ProjectionDrawSlot::WrongOutline, true);
    }
}

} // namespace lholo::projection::detail
