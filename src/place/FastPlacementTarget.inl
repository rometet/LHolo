// A natural use owns its hit. Subsequent uses must clip the live BlockSource,
// since the client's cached crosshair may still refer to the original support.
struct FastTarget {
    ProjectionTarget plan;
    HitResult hit;
    std::int64_t key;
    bool merge{};
    bool rebuildHit{};
};

bool fastMatches(Block const& ghost,Block const& actual) {
    return ghost.getTypeName()==actual.getTypeName()
        && (ghost.mNetworkId==actual.mNetworkId
            || (coverageConnection(ghost.getTypeName()) ? coverageMatches(ghost,actual)
                                                        : placementPredictionMatches(actual,ghost)));
}

bool exposedHalf(Block const& slab, unsigned face, float y) {
    if (!slab.getBlockType().isSlabBlock() || isDoubleSlab(slab) || face>1
        || !(std::abs(y-.5f)<.002f)) return false;
    auto half=serializedState(slab,"minecraft:vertical_half");
    auto old=serializedState(slab,"top_slot_bit");
    return (!half.empty() || !old.empty())
        && (half.empty() || half==(face ? "bottom":"top"))
        && (old.empty() || old==(face ? "0":"1"));
}

std::optional<FastTarget> fastPick(LocalPlayer& p, Vec3 eye,float reach,
    fast::Stop& reason, HitResult const* initial,std::optional<fast::FirstClick> const& first,
    bool allowLiveHit=false) {
    using fast::Stop;
    reason=Stop::Hit;
    auto& region=p.getDimensionBlockSource();
    auto hit=p.traceRay(reach,true,true);
    bool rebuildHit=false;
    if (initial) {
        // Cached hits can survive a correction, movement or an earlier callback.
        if (hit.mType!=HitResultType::Tile || hit.mIsHitLiquid || hit.mIndirectHit
            || initial->mIsHitLiquid || initial->mIndirectHit
            || hit.mBlock!=initial->mBlock || hit.mFacing!=initial->mFacing) return {};
        rebuildHit=!(std::abs(hit.mPos.x-initial->mPos.x)<.002f
              && std::abs(hit.mPos.y-initial->mPos.y)<.002f
              && std::abs(hit.mPos.z-initial->mPos.z)<.002f);
        // A moving cursor can change slab half. Predict and dispatch from
        // the same live hit. After equipment changes require a strict recheck.
        if (rebuildHit && !allowLiveHit) return {};
        if (!rebuildHit) hit=*initial;
    }
    auto const at=hit.mBlock;
    auto const v=hit.mPos;
    auto const f=hit.mFacing;
    float x=v.x-eye.x,y=v.y-eye.y,z=v.z-eye.z;
    if (hit.mType!=HitResultType::Tile || hit.mIsHitLiquid || hit.mIndirectHit
        || f>=6 || !(x*x+y*y+z*z<=reach*reach) || !region.hasChunksAt(at,1,false)) return {};
    auto const& support=region.getBlock(at);
    if (support.isAir() || support.getMaterial().mLiquid) return {};
    if (!p.isSneaking() && detail::isInteractivePlacementSupport(support)
        && !coverageConnection(support.getTypeName())) {
        reason=Stop::Interaction;
        return {};
    }
    auto cell=neighborOf(at,f);
    auto canReplace=[&](BlockPos pos,Block const& live,Block const& wanted) {
        return !live.getMaterial().mLiquid && live.getBlockType().canBeBuiltOver(
            live,region,pos,wanted.getBlockType());
    };
    bool half=exposedHalf(support,f,v.y-at.y);
    auto here=projection::queryProjection(p,at);
    bool merge=half && here.block && isDoubleSlab(*here.block);
    if (merge || (here.block && canReplace(at,support,*here.block))) cell=at;
    if (!region.hasChunksAt(cell,1,false) || !region.getExtraBlock(cell).isAir()) return {};
    reason=Stop::Projection;
    auto ghost=cell==at ? here : projection::queryProjection(p,cell);
    auto const& live=region.getBlock(cell);
    if (!ghost.block || ghost.block->isAir() || ghost.block->getMaterial().mLiquid
        || (!live.isAir() && (fastMatches(*ghost.block,live)
            || (!merge && !canReplace(cell,live,*ghost.block))))
        || placementState().autoPlacementSuppressed(packBlockPos(cell),GetTickCount64())) return {};
    reason=Stop::Support;
    if (at!=cell && !detail::isValidPlacementSupport(region,at,*ghost.block)) return {};
    reason=Stop::Family;
    std::string_view n=ghost.block->getTypeName();
    if (!n.starts_with("minecraft:") || n.ends_with("_door") || n.ends_with("_bed")
        || n=="minecraft:bed" || (isDoubleSlab(*ghost.block) && !merge)
        || !serializedState(*ghost.block,"upper_block_bit").empty()
        || (half && n==support.getTypeName())) return {};
    if (first && !first->allows(fast::restriction.load(),f,cell.x,cell.y,cell.z)) return {};
    ProjectionTarget plan{cell,at,f,ghost.block,v};
    plan.orientationClass=detail::NativeOrientationClass::Stable;
    plan.itemSpecificPrediction=true;
    return FastTarget{plan,hit,packBlockPos(cell),merge,rebuildHit};
}

bool fastPredict(LocalPlayer& p,FastTarget const& target,int slot,
                 std::optional<fast::FirstClick> const& first) {
    auto const& t=target.plan;
    auto const& held=p.getInventory().getItem(slot);
    auto const* block=stackBlock(held);
    if (!block || held.isNull() || swapCount(held)<=0 || isNonBuildingHotbarItem(held)
        || held.mUserData) return false;
    Vec3 relative{t.clickPos.x-t.at.x,t.clickPos.y-t.at.y,t.clickPos.z-t.at.z};
    if (target.merge) {
        auto const& live=p.getDimensionBlockSource().getBlock(t.cell);
        // SlabItem combines on the exposed internal face. Generic block
        // prediction returns a single slab and mayPlace sees an occupied cell.
        return exposedHalf(live,t.face,relative.y) && live.getTypeName()==block->getTypeName()
            && slabPair(live,*t.block,held);
    }
    if (block->getTypeName()!=t.block->getTypeName()) return false;
    auto predict=[&](uchar face,Vec3 hit)->Block const& {
        return block->getBlockType().getPlacementBlock(p,t.cell,face,hit,held.getAuxValue());
    };
    auto const& result=predict(t.face,relative);
    if (!fastMatches(*t.block,result)) return false;
    if (first && fast::retain && first->material==t.block->getTypeName()) {
        // Counterfactual prediction only. The native call always gets the live hit.
        auto const& remembered=predict(static_cast<uchar>(first->face),{first->x,first->y,first->z});
        if (!fastMatches(*t.block,remembered)) return false;
        if (!serializedState(*t.block,"minecraft:cardinal_direction").empty()
            || !serializedState(*t.block,"direction").empty()
            || !serializedState(*t.block,"facing_direction").empty()) {
            auto quadrant=[](float yaw){return static_cast<int>(std::floor((yaw+45.f)/90.f)) & 3;};
            if (quadrant(first->yaw)!=quadrant(p.getRotation().y)) return false;
        }
    }
    return p.getDimensionBlockSource().mayPlace(result,t.cell,t.face,&p,false,relative);
}
