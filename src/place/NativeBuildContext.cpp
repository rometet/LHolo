// LHolo - scoped native GameMode::buildBlock context.
//
// The native call is made with a complete, temporary hit/build/rotation context
// that matches the already-validated plan. Every field is restored before the
// function returns, including on an exception. This is not a fabricated tick or
// a server acknowledgement: it is the same local client call path with the
// target/click context the planner proved.

#include "place/NativeBuildRouting.h"
#include "place/NativeBuildPolicy.h"

#include "mc/world/actor/player/Player.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/entity/components/ActorHeadRotationComponent.h"
#include "mc/entity/components/ActorRotationComponent.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/item/HandSlot.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/phys/HitResult.h"

#include <exception>

namespace lholo::place::detail {
namespace {

struct ScopedNativeContext {
    HitResult&                   hit;
    HitResult const              savedHit;
    GameMode::BuildContext&      context;
    GameMode::BuildContext const savedContext;
    ActorRotationComponent*      rotation{};
    ActorHeadRotationComponent*  head{};
    Vec2                         savedRotation{};
    Vec2                         savedPreviousRotation{};
    float                        savedHead{};
    float                        savedPreviousHead{};

    ScopedNativeContext(
        Player& player,
        HitResult& hitResult,
        GameMode& mode,
        bool rotate
    )
        : hit(hitResult),
          savedHit(hitResult),
          context(mode.mBuildContext.get()),
          savedContext(mode.mBuildContext.get()) {
        // Ordinary nonrotating builds must not acquire or modify rotation
        // components. Never create components to satisfy an assisted build.
        if (!rotate) return;
        auto body = player.getEntityContext().tryGetComponent<ActorRotationComponent>();
        if (!body) return;
        rotation = &*body;
        savedRotation = rotation->mRot.get();
        savedPreviousRotation = rotation->mRotPrev.get();
        auto headComponent = player.getEntityContext().tryGetComponent<ActorHeadRotationComponent>();
        if (headComponent) {
            head = &*headComponent;
            savedHead = head->mYHeadRot;
            savedPreviousHead = head->mYHeadRotO;
        }
    }

    void restore() noexcept {
        hit = savedHit;
        context = savedContext;
        if (rotation) {
            rotation->mRot = savedRotation;
            rotation->mRotPrev = savedPreviousRotation;
        }
        if (head) {
            head->mYHeadRot = savedHead;
            head->mYHeadRotO = savedPreviousHead;
        }
    }

    ~ScopedNativeContext() noexcept { restore(); }

    ScopedNativeContext(ScopedNativeContext const&)            = delete;
    ScopedNativeContext& operator=(ScopedNativeContext const&) = delete;
};

} // namespace

static NativeBuildResult buildInScope(
    Player& player,
    NativeBuildRequest const& request,
    bool applyRotation, HitResult const* realHit
) {
    NativeBuildResult result{};
    auto const& gameMode = player.mGameMode.get();
    if (!gameMode) return result;

    auto& hit = player.getLevel().getHitResult();
    ScopedNativeContext scope(player, hit, *gameMode, applyRotation);
    if (applyRotation && !scope.rotation) return result;

    if (realHit) {
        hit = *realHit;
    } else {
        hit.mType          = HitResultType::Tile;
        hit.mBlock         = BlockPos{request.supportX, request.supportY, request.supportZ};
        hit.mFacing        = request.face;
        hit.mPos           = Vec3{request.clickX, request.clickY, request.clickZ};
        hit.mStartPos      = player.getEyePos();
        hit.mRayDir        = player.getViewVector(1.0f);
        hit.mIndirectHit   = false;
        hit.mIsHitLiquid   = false;
        hit.mLiquidFacing  = 0;
        hit.mLiquid        = {};
        hit.mLiquidPos     = {};
    }
    auto& context = scope.context;
    context.mHasBuildDirection                = false;
    context.mHasLastBuiltPosition             = false;
    context.mLastBuildBlockWasInteractive     = false;
    context.mLastBuildBlockAlignedPlacement   = false;
    context.mLastBuildBlockHadSuccessfulUse   = false;
    context.mLastBuiltBlockPosition           = {};
    context.mBuildDirection                   = {};
    context.mNextBuildPos                     = {};
    context.mInitialClickPos                  = hit.mPos;
    context.mContinueFacing                   = request.face;
    context.mLastBuildHandSlot                = HandSlot::Mainhand;
    context.mActionMode                       = GameMode::BuildActionMode::None;

    if (applyRotation) {
        scope.rotation->mRot = Vec2{request.pitch, request.yaw};
        scope.rotation->mRotPrev = Vec2{request.pitch, request.yaw};
        // The genuine AuthInput was already forwarded. Keep interpolation
        // coherent only during this synchronous call and restore both original
        // values afterward. Never create a missing head component.
        if (scope.head) {
            scope.head->mYHeadRot = request.yaw;
            scope.head->mYHeadRotO = request.yaw;
        }
    }

    NativeSendObservation observation{};
    observation.expected = &request;
    NativeSendObservationScope observeScope(observation);
    NativeDispatchScope dispatchScope;
    try {
        result.submitted = gameMode->buildBlock(
            BlockPos{request.supportX, request.supportY, request.supportZ},
            request.face,
            HandSlot::Mainhand,
            false);
    } catch (...) {
        // ScopedNativeContext restores inside the exception path. The caller's
        // native callback boundary reports/logs, and no legacy action is sent.
        throw;
    }
    result.verifiedPlace = observation.verified();
    result.sendObserved = observation.placePackets != 0;
    result.localApplied = !player.getDimensionBlockSource()
        .getBlock(BlockPos{request.cellX, request.cellY, request.cellZ}).isAir();
    return result;
}

NativeBuildResult nativeBuildWithContext(Player& player, NativeBuildRequest const& request, bool rotate) {
    return buildInScope(player, request, rotate, nullptr);
}
NativeBuildResult nativeBuildFromHit(Player& player, NativeBuildRequest const& request, HitResult const& hit) {
    if (request.rotationRequired || hit.mType!=HitResultType::Tile || hit.mIndirectHit || hit.mIsHitLiquid
        || hit.mBlock!=BlockPos{request.supportX,request.supportY,request.supportZ}
        || hit.mFacing!=request.face || hit.mPos!=Vec3{request.clickX,request.clickY,request.clickZ}) return {};
    return buildInScope(player, request, false, &hit);
}
} // namespace lholo::place::detail
