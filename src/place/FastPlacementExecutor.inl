fast::Identity fastOwner(LocalPlayer& p) {
    return {&p,&p.getLevel(),&p.getDimensionBlockSource(),static_cast<fast::U64>(p.getRuntimeID()),
        placementState().placementSessionEpoch(),static_cast<int>(p.getDimensionId())};
}

fast::Session fastSession;
std::optional<fast::U64> fastSwapFailure;

void reconcileFastSwap() {
    if (fastSwapFailure && *fastSwapFailure!=fast::inventorySync.load()) {
        detail::native_inventory_swap::failed=false;
        fastSwapFailure.reset();
    }
}

struct FastAdapter {
    LocalPlayer& p;
    fast::Session& session;
    Vec3 eye;
    float reach;
    HitResult const* initial;
    fast::NaturalUse* natural;
    int selected;
    bool swapped{};
    unsigned completed{};
    fast::Stop reason{fast::Stop::Hit};
    detail::FastSendTrace trace{};

    bool owned() const {
        auto client=ll::service::getClientInstance();
        auto& state=placementState();
        bool const down=(GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        state.observeEasyMultiPhysicalInput(down);
        // A released quick tap may finish its first target, like manual mode.
        // Once that click is recorded, physical release stops further multi-place.
        bool const initialFreshPick=natural && natural->freshPress && !session.first;
        return client && client->getLocalPlayer()==&p && client->isInGameInputEnabled()
            && client->allowPicking() && !structure::isGuiVisible()
            && state.easyMultiInputActive(down || initialFreshPick) && !detail::externalRotationPlacementBusy(p)
            && fast::held() && fast::presses==session.press && fastOwner(p)==session.owner
            && !detail::native_inventory_swap::failed && !placementState().pendingInventorySwap()
            && !detail::nativeBuildBusy(p) && !detail::rotationPlacementBusy(p)
            && gPendingBdsStops.empty() && p.mGameMode.get() && p.getItemUseDuration()==0
            && p.getSelectedItemSlot()==selected
            && static_cast<fast::U64>(p.getLevel().getCurrentTick().tickID)==session.tick;
    }

    auto pick() {
        trace={};
        swapped=false;
        auto const& hand=p.getInventory().getItem(selected);
        if (natural && !hand.isNull() && !stackBlock(hand) && isNonBuildingHotbarItem(hand)) {
            reason=fast::Stop::Interaction;
            natural->passThrough=true;
            return std::optional<FastTarget>{};
        }
        bool const follow=natural && !natural->freshPress && session.first.has_value()
            && (GetAsyncKeyState(VK_RBUTTON)&0x8000)!=0;
        auto target=fastPick(p,eye,reach,reason,initial,session.first,true,follow);
        if (target && natural) natural->claimed=true;
        if (!target && natural) {
            // Off-projection admission is decided by routeFast's shared target
            // check. Only genuine item interactions bypass the placement owner.
            if (reason==fast::Stop::Interaction
                || isNonBuildingHotbarItem(p.getInventory().getItem(selected))) {
                natural->passThrough=true;
            }
        }
        if (target && !completed) updateAimedProjectedBlockName(target->plan.block);
        return target;
    }

    int destination() {
        auto& inventory=p.getInventory();
        int const empty=fast::emptySlot(selected,[&](int i){return inventory.getItem(i).isNull();});
        if (empty>=0) return empty;
        auto const history=placementState().materialHistory();
        auto const now=GetTickCount64();
        return fast::replacementSlot(selected,[&](int i){
            auto const& item=inventory.getItem(i);
            return stackBlock(item) && !isNonBuildingHotbarItem(item) && !item.mUserData;
        },[&](int i){
            auto const& item=inventory.getItem(i);
            for(int j=0;j<9;++j) {
                if(j==i || fast::locked(j)) continue;
                auto const& other=inventory.getItem(j);
                if(!other.isNull() && !other.mUserData && other.getIdAux()==item.getIdAux()
                    && swapBlockId(other)==swapBlockId(item)) return true;
            }
            return false;
        },[&](int i){
            // Share use history with ordinary Easy. A sequence number breaks
            // ties between rapid placements in the same clock interval.
            auto const& stack=inventory.getItem(i);
            return std::tuple{history.recurring(stack.getIdAux(),now),placementState().hotbarSlotUsedAt(i),
                session.lastUsed[i],swapCount(stack)};
        });
    }

    fast::Session::Pending evidence(FastTarget const& t,int slot) const {
        auto& region=p.getDimensionBlockSource();
        auto const& item=p.getInventory().getItem(slot);
        return {t.key,static_cast<unsigned>(region.getBlock(t.plan.at).mNetworkId),
            static_cast<unsigned>(region.getBlock(t.plan.cell).mNetworkId),
            static_cast<unsigned>(t.plan.block->mNetworkId),item.isNull()?0:item.getIdAux(),swapCount(item),
            swapNetIdentity(item),t.plan.face,packBlockPos(t.plan.at)};
    }

    bool prepare(FastTarget& t) {
        using fast::Stop;
        reason=Stop::Material;
        if (t.second && session.thisTick.contains(packBlockPos(t.companion))) {
            reason=Stop::Visited;
            return false;
        }
        auto const& want=t.merge ? p.getDimensionBlockSource().getBlock(t.plan.cell) : *t.plan.block;
        bool protectedMatch=false;
        auto usable=[&](int i) {
            auto const& item=p.getInventory().getItem(i);
            auto* b=item.isNull()?nullptr:stackBlock(item);
            bool const matches=isDoubleSlab(want) ? b && slabPair(*b,want,item)
                               : t.second ? !item.isNull() && item.getIdAux()==t.pairedItem
                                        : b && b->getTypeName()==want.getTypeName();
            if (matches && fast::locked(i)) {protectedMatch=true;return false;}
            return matches && swapCount(item)>0
                && !isNonBuildingHotbarItem(item) && !item.mUserData
                && (!t.merge || slabPair(want,*t.plan.block,item));
        };
        // The selected stack is the common path. When its native prediction
        // fails, only a different item variant could change that prediction.
        int slot=selected;
        auto compatible=[&](int i) {
            reason=Stop::Prediction;
            return fastPredict(p,t,i,session.first);
        };
        if (!usable(slot) || !compatible(slot)) {
            auto const& hand=p.getInventory().getItem(selected);
            bool const tested=reason==Stop::Prediction;
            // Prefer the largest stack within each tier. Reuse the prediction
            // only when a larger stack is the same block and variant.
            auto tier=[&](int begin,int end) {
                return fast::bestInTier(begin,end,selected,
                    [&](int i){return swapCount(p.getInventory().getItem(i));},
                    [&](int i,int best) {
                        if (!usable(i)) return false;
                        auto const& candidate=p.getInventory().getItem(i);
                        auto same=[&](auto const& other) {
                            return candidate.getIdAux()==other.getIdAux() && swapBlockId(candidate)==swapBlockId(other);
                        };
                        if (tested && same(hand)) return false;
                        return (best>=0 && same(p.getInventory().getItem(best))) || compatible(i);
                    });
            };
            slot=tier(0,9);
            if (slot<0) slot=tier(9,36);
            if (slot<0) {
                if (protectedMatch && reason==Stop::Material) reason=Stop::Locked;
                return false;
            }
        }
        reason=Stop::Uncertain;
        if (auto it=session.uncertain.find(t.key); it!=session.uncertain.end()) {
            auto const& pending=it->second;
            if (pending.observed==evidence(t,slot)) {
                // A timeout or an unrelated packet proves nothing. Allow one
                // retry only after a fresh server update of the unspent hand,
                // with the same empty cell, support, item and legal prediction.
                if (!pending.unspent || slot!=pending.slot || selected!=slot
                    || session.tick<=pending.tick || session.tick-pending.tick<2
                    || (fast::slotUpdates[slot].load()==pending.revision
                        && fast::inventorySync.load()==pending.fullRevision)
                    || !session.retried.insert(t.key).second) return false;
                if (session.tick-pending.tick>=4) {
                    session.slowTick=session.tick;
                    session.attemptLimit=session.attempts;
                }
            }
            session.uncertain.erase(it);
        }
        bool const changing=slot!=selected;
        auto snapshot=evidence(t,slot);
        trace.runtime=session.owner.runtime;
        trace.item=snapshot.item;
        trace.count=snapshot.count;
        trace.slot=slot;
        auto const& source=p.getInventory().getItem(slot);
        auto const blockId=swapBlockId(source);
        reason=Stop::Inventory;
        if (slot>=9) {
            int dst=destination();
            // The existing 0tick primitive verifies both live slots and the
            // single native Normal transaction before returning success.
            if (dst<0) { if (fast::protectedSlots.load()) reason=Stop::Locked; return false; }
            if (!owned() || fast::locked(dst)) return false;
            trace.slot=dst;
            auto const& outgoing=p.getInventory().getItem(dst);
            auto const previous=swapNetIdentity(outgoing);
            bool const vacant=outgoing.isNull();
            auto const previousBlock=swapBlockId(outgoing);
            if (dst==selected) session.pendingEquipment=dst;
            if (!tryNativePredictedSwap(p,slot,dst)) {
                if (detail::native_inventory_swap::failed) fastSwapFailure=fast::inventorySync.load();
                return false;
            }
            if (!owned()) return false;
            auto const& returned=p.getInventory().getItem(slot);
            auto const& arrived=p.getInventory().getItem(dst);
            if (trace.normals!=1 || arrived.isNull() || arrived.mUserData
                || swapBlockId(arrived)!=blockId || swapNetIdentity(arrived)!=snapshot.generation
                || arrived.getIdAux()!=snapshot.item || swapCount(arrived)!=snapshot.count
                || returned.isNull()!=vacant || (!vacant &&
                (swapNetIdentity(returned)!=previous || swapBlockId(returned)!=previousBlock))) {
                fastSwapFailure=fast::inventorySync.load();
                detail::native_inventory_swap::failed=true;
                return false;
            }
            swapped=true;
            slot=dst;
            session.pendingEquipment=slot;
        }
        if (!owned() || fast::locked(slot) || !selectActualHotbarSlot(p,slot)) return false;
        if (selected!=slot) session.pendingEquipment=slot;
        selected=session.hand=slot;
        auto unchanged=[&] {
            auto const& live=p.getInventory().getItem(slot);
            return !live.isNull() && snapshot==evidence(t,slot)
                && swapBlockId(live)==blockId && !live.mUserData;
        };
        if (!owned() || !unchanged() || trace.conflict || trace.places) return false;
        reason=Stop::Prediction;
        if (changing && !fastPredict(p,t,selected,session.first)) return false;
        if (session.pendingEquipment==selected) {
            reason=Stop::Equipment;
            if (!owned() || (!trace.equips && !sendEquipmentBeforeNativeBuild(
                p,selected,p.getInventory().getItem(selected)))) return false;
            if (trace.conflict || trace.equips!=1 || !owned() || !unchanged()) return false;
            session.pendingEquipment=-1;
        }
        if (trace.conflict || trace.places || !owned()) return false;
        // A swap or equipment send can re-enter client code. Re-clip only
        // across that boundary, never for each unchanged held stack.
        if (changing || trace.equips) {
            auto now=p.getEyePos();
            if (eye.x!=now.x || eye.y!=now.y || eye.z!=now.z || reach!=p.getPickRange()
                || !unchanged()) return false;
            auto check=fastPick(p,eye,reach,reason,&t.hit,session.first,true);
            if (!check || check->key!=t.key || check->plan.block!=t.plan.block
                || check->merge!=t.merge
                || check->second!=t.second || (t.second && check->companion!=t.companion)
                || !fastPredict(p,*check,slot,session.first)) return false;
            // Preserve an earlier decision to rebuild the original click.
            // Dispatch exactly the point that passed the final prediction.
            check->rebuildHit |= t.rebuildHit;
            t=std::move(*check);
        }
        return true;
    }

    fast::FirstClick click(FastTarget const& t) const {
        if (session.first) return {};
        auto const& v=t.hit.mPos;
        auto const& at=t.plan.at;
        return {t.plan.face,v.x-at.x,v.y-at.y,v.z-at.z,p.getRotation().y,t.plan.cell.x,t.plan.cell.y,t.plan.cell.z,std::string(t.plan.block->getTypeName())};
    }

    fast::Result place(FastTarget const& t) {
        using fast::Result;
        if (fast::locked(selected)) return Result::Corrected;
        auto const& item=p.getInventory().getItem(selected);
        auto request=makeNativeBuildRequest(p,t.plan,selected,item);
        request.fastIdAux=item.getIdAux();
        auto const net=swapNetIdentity(item);
        auto const blockId=swapBlockId(item);
        auto before=evidence(t,selected);
        bool submitted;
        if (natural && (t.rebuildHit || (natural->borrowedSlot>=0 && (swapped || selected!=natural->borrowedSlot)))) {
            auto* use=std::exchange(natural,nullptr);
            initial=nullptr;
            use->rebuilt=true;
            submitted=use->submitted=detail::nativeBuildFromHit(p,request,t.hit).submitted;
        } else if (natural) {
            detail::NativeSendObservation observation{};
            observation.expected=&request;
            detail::NativeSendObservationScope observe(observation);
            auto* use=std::exchange(natural,nullptr);
            initial=nullptr;
            submitted=use->invoke();
            auto client=ll::service::getClientInstance();
            if (!client || client->getLocalPlayer()!=&p || session.owner!=fastOwner(p)) return Result::Corrected;
            if (submitted && use->start && !use->nested && !trace.places && !trace.conflict
                && before==evidence(t,selected)) return Result::Armed;
        } else {
            submitted=detail::nativeBuildFromHit(p,request,t.hit).submitted;
        }
        auto client=ll::service::getClientInstance();
        if (!client || client->getLocalPlayer()!=&p || session.owner!=fastOwner(p)) return Result::Corrected;
        auto& region=p.getDimensionBlockSource();
        if (t.second && (submitted || trace.places)) session.thisTick.insert(packBlockPos(t.companion));
        if (!submitted || trace.conflict || trace.places!=1
            || (t.second && !fastMatches(*t.second,region.getBlock(t.companion)))
            || ((!t.merge && isDoubleSlab(*t.plan.block))
                ? !singleForDouble(region.getBlock(t.plan.cell),*t.plan.block)
                : !fastMatches(*t.plan.block,region.getBlock(t.plan.cell)))) {
            if (trace.places || trace.conflict) {
                auto observed=evidence(t,selected);
                // A locally depleted stack does not prove a rejection.
                bool const unspent=!t.merge && !t.second && !trace.conflict && trace.places==1
                    && p.getPlayerGameType()==GameType::Survival && observed==before
                    && region.getBlock(t.plan.cell).isAir();
                session.uncertain[t.key]={observed.count ? observed : before,selected,
                    fast::slotUpdates[selected].load(),session.tick,unspent,fast::inventorySync.load()};
            }
            return Result::NoProgress;
        }
        placementState().recordLocalPlacement(t.key,GetTickCount64(),session.tick);
        if (t.second) placementState().recordLocalPlacement(packBlockPos(t.companion),GetTickCount64(),session.tick);
        ++completed;
        session.lastUsed[selected]=++session.useSequence;
        auto const now=GetTickCount64();
        placementState().noteHotbarSlotUsed(selected,now);
        placementState().recordMaterialUse(before.item,now);
        telemetry::count(telemetry::Event::NativeLocalConfirm);
        auto const& after=p.getInventory().getItem(selected);
        int expected=request.itemCount-(p.getPlayerGameType()==GameType::Survival);
        if (expected ? (after.isNull() || after.mUserData || swapBlockId(after)!=blockId || swapNetIdentity(after)!=net || after.getIdAux()!=request.fastIdAux || swapCount(after)!=expected)
                     : !after.isNull() && swapCount(after)!=0) return Result::Corrected;
        return Result::Applied;
    }
};

void restoreFastHand(LocalPlayer& p) {
    if (fastSession.active || fastSession.originalHand<0) return;
    int const slot=std::exchange(fastSession.originalHand,-1);
    if (!fast::restoreHand || fastSession.press!=fast::presses || fastSession.owner!=fastOwner(p)
        || fastSession.hand!=p.getSelectedItemSlot() || fastSession.hand==slot
        || fastSession.pendingEquipment>=0 || detail::native_inventory_swap::failed
        || placementState().pendingInventorySwap() || detail::nativeBuildBusy(p)
        || detail::rotationPlacementBusy(p) || detail::externalRotationPlacementBusy(p)
        || p.getItemUseDuration()!=0 || !gPendingBdsStops.empty()) return;
    // Selection only. Never roll back an inventory transaction on release.
    selectActualHotbarSlot(p,slot);
}

void runFastPlacement(LocalPlayer& p,fast::NaturalUse* use=nullptr) {
    auto& state=placementState();
    bool const down=(GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    bool const freshPress=use && use->freshPress;
    state.observeEasyMultiPhysicalInput(down);
    if (!fast::hooksReady || !fast::held() || fastSession.active || detail::fastSend || detail::nativeDispatchInProgress()
        || !detail::native_inventory_swap::nativeSwapEnabled(p)) return;
    auto client=ll::service::getClientInstance();
    if (!client || client->getLocalPlayer()!=&p) return;
    reconcileFastSwap();
    if (!client->isInGameInputEnabled() || !client->allowPicking() || structure::isGuiVisible()
        || !state.easyMultiInputActive(down || freshPress) || detail::externalRotationPlacementBusy(p)) {
        fast::release();
        return;
    }
    auto const& hit=client->getLatestHitResult();
    if (hit.mType==HitResultType::Entity) { if (use) fast::release(); return; }
    auto eye=p.getEyePos(), dir=p.getViewVector(1.f);
    auto reach=p.getPickRange();
    if (!projection::detail::checkedVoxelRayOrigin({eye.x,eye.y,eye.z},{dir.x,dir.y,dir.z},reach)) return;
    auto tick=static_cast<fast::U64>(p.getLevel().getCurrentTick().tickID);
    auto owner=fastOwner(p);
    auto gesture=fast::presses.load();
    int hand=p.getSelectedItemSlot();
    if (hand<0 || hand>=9 || (gesture==fastSession.press &&
        (owner!=fastSession.owner || (fastSession.hand>=0 && hand!=fastSession.hand)))) {
        fastSession.originalHand=-1;
        fast::release();
        return;
    }
    fastSession.enter(owner,tick,gesture);
    if (fastSession.hand<0 && fast::restoreHand) fastSession.originalHand=hand;
    fastSession.hand=hand;
    HitResult const* initial=nullptr;
    if (use) {
        auto matches=[&](HitResult const& h) {
            return h.mType==HitResultType::Tile && h.mBlock==use->at && h.mFacing==use->face;
        };
        if (matches(hit)) initial=&hit;
        else if (matches(p.getLevel().getHitResult())) initial=&p.getLevel().getHitResult();
        else return;
    }
    FastAdapter api{p,fastSession,eye,reach,initial,use,p.getSelectedItemSlot()};
    struct Reset { ~Reset(){ detail::fastSend=nullptr; } } reset;
    detail::fastSend=&api.trace;
    auto stop=fast::run(fastSession,api);
    fast::lastStop=stop;
    auto const hudStop=stop==fast::Stop::Owner && detail::native_inventory_swap::failed
        ? fast::Stop::Inventory : stop;
    fast::report(hudStop,GetTickCount64(),api.completed!=0);
    if (api.completed && use) LHolo::getInstance().getSelf().getLogger().debug(
        "FAST tick={} thread={} natural={} local={} stop={} firstFace={}",tick,GetCurrentThreadId(),
        use!=nullptr,api.completed,fast::reasons[static_cast<unsigned>(stop)],
        fastSession.first ? int(fastSession.first->face) : -1);
}
