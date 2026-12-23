// A natural use owns its hit. Subsequent uses must clip the live BlockSource,
// since the client's cached crosshair may still refer to the original support.
struct FastTarget {
    ProjectionTarget plan;
    HitResult hit;
    std::int64_t key;
    bool merge{};
    bool rebuildHit{};
    BlockPos companion{};
    Block const* second{};
    bool door{};
    int pairedItem{};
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
    bool allowLiveHit=false, bool followHeldAim=false) {
    using fast::Stop;
    reason=Stop::Hit;
    auto& region=p.getDimensionBlockSource();
    auto hit=p.traceRay(reach,true,true);
    bool rebuildHit=false;
    if (initial) {
        // Cached hits can survive a correction, movement or an earlier callback.
        if (hit.mType!=HitResultType::Tile || hit.mIsHitLiquid || hit.mIndirectHit
            || initial->mIsHitLiquid || initial->mIndirectHit) return {};
        // Only the initial pick of an established hold may follow a new
        // face. After selection, a changed target invalidates the whole plan.
        bool const moved=hit.mBlock!=initial->mBlock || hit.mFacing!=initial->mFacing;
        if (moved && !followHeldAim) return {};
        rebuildHit=moved || !(std::abs(hit.mPos.x-initial->mPos.x)<.002f
              && std::abs(hit.mPos.y-initial->mPos.y)<.002f
              && std::abs(hit.mPos.z-initial->mPos.z)<.002f);
        // A moving cursor can change slab half. Predict and dispatch from
        // the same live hit. Equipment changes also require a fresh prediction.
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
        || placementState().autoPlacementSuppressed(packBlockPos(cell),GetTickCount64())
        || placementState().recentPlacementActive(packBlockPos(cell),GetTickCount64())) return {};
    reason=Stop::Support;
    if (at!=cell && !detail::isValidPlacementSupport(region,at,*ghost.block)) return {};
    reason=Stop::Family;
    std::string_view n=ghost.block->getTypeName();
    bool const door=isTwoBlockDoor(*ghost.block);
    bool const bed=n=="minecraft:bed" || n.ends_with("_bed");
    if (!n.starts_with("minecraft:") || (isDoubleSlab(*ghost.block) && !merge && (!live.isAir() || half))
        || (!door && (!serializedState(*ghost.block,"upper_block_bit").empty() || n.ends_with("_door")))
        || (half && n==support.getTypeName())) return {};
    if (first && !first->allows(fast::restriction.load(),f,cell.x,cell.y,cell.z)) return {};
    ProjectionTarget plan{cell,at,f,ghost.block,v};
    plan.orientationClass=detail::NativeOrientationClass::Stable;
    plan.itemSpecificPrediction=true;
    FastTarget target{plan,hit,packBlockPos(cell),merge,rebuildHit};
    if (door || bed) {
        // Only the lower/foot item use owns both projected cells.
        auto const halfKey=door?"upper_block_bit":"head_piece_bit";
        if (f!=1 || cell==at || !live.isAir() || serializedState(*ghost.block,halfKey)!="0") return {};
        uchar side=1;
        auto const direction=serializedState(*ghost.block,"direction");
        if (bed) {
            if (direction.size()!=1 || direction[0]<'0' || direction[0]>'3') return {};
            constexpr uchar bedFaces[]{3,4,2,5};
            side=bedFaces[direction[0]-'0'];
        }
        auto const other=neighborOf(cell,side);
        auto const key=packBlockPos(other);
        if (!region.hasChunksAt(other,1,false) || !region.getBlock(other).isAir()
            || !region.getExtraBlock(other).isAir() || placementState().recentPlacementActive(key,GetTickCount64())
            || placementState().autoPlacementSuppressed(key,GetTickCount64())) return {};
        auto second=projection::queryProjection(p,other);
        if (!second.block || second.block->getTypeName()!=n || serializedState(*second.block,halfKey)!="1"
            || (bed && (serializedState(*second.block,"direction")!=direction
                || !detail::isValidPlacementSupport(region,neighborOf(other,0),*ghost.block)))) return {};
        auto item=block::makePlacementItem(*ghost.block);
        if (item.isNull()) return {};
        target.pairedItem=item.getIdAux();
        target.second=second.block;
        target.companion=other;
        target.door=door;
    }
    return target;
}

bool fastPredict(LocalPlayer& p,FastTarget const& target,int slot,
                 std::optional<fast::FirstClick> const& first) {
    auto const& t=target.plan;
    auto const& held=p.getInventory().getItem(slot);
    auto const* block=stackBlock(held);
    if (target.second && !held.isNull() && held.getIdAux()==target.pairedItem) block=t.block;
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
    bool const firstSlab = isDoubleSlab(*t.block);
    if (firstSlab ? !slabPair(*block,*t.block,held) : block->getTypeName()!=t.block->getTypeName()) return false;
    auto const required=detail::supportOrientation(*t.block,serializedState);
    if(required.kind!=detail::SupportOrientation::Free) {
        auto const& support=p.getDimensionBlockSource().getBlock(t.at);
        if(support.isAir() || t.face>=6 || !required.accepts(t.face,
            neighborOf(t.at,t.face)==t.cell,detail::supportOrientation(support,serializedState))) return false;
    }
    auto predict=[&](uchar face,Vec3 hit)->Block const& {
        return block->getBlockType().getPlacementBlock(p,t.cell,face,hit,held.getAuxValue());
    };
    auto const& result=predict(t.face,relative);
    if (firstSlab) {
        auto& region = p.getDimensionBlockSource();
        return region.getBlock(t.cell).isAir() && slabPair(result,*t.block,held)
            && region.mayPlace(result,t.cell,t.face,&p,false,relative);
    }
    if(required.kind!=detail::SupportOrientation::Free
        && required!=detail::supportOrientation(result,serializedState)) return false;
    if (target.door && (!placementPredictionMatches(result,*t.block,target.second)
        || !block->getBlockType().mayPlace(p.getDimensionBlockSource(),t.cell))) return false;
    if (target.second && !target.door && (serializedState(result,"head_piece_bit")!="0"
        || serializedState(result,"direction")!=serializedState(*t.block,"direction"))) return false;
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
