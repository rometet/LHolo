fast::Identity fastOwner(LocalPlayer& p) {
    return {&p,&p.getLevel(),&p.getDimensionBlockSource(),static_cast<fast::U64>(p.getRuntimeID()),
        placementState().placementSessionEpoch(),static_cast<int>(p.getDimensionId())};
}

fast::Session fastSession;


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
        return client && client->getLocalPlayer()==&p && client->isInGameInputEnabled()
            && client->allowPicking() && !structure::isGuiVisible()
            && placementState().easyMultiMode() && placementState().enabled()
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
        auto target=fastPick(p,eye,reach,reason,initial,session.first);
        if (!target && natural && (reason==fast::Stop::Interaction
            || (reason==fast::Stop::Projection && isNonBuildingHotbarItem(p.getInventory().getItem(selected)))))
            natural->passThrough=true;
        updateAimedProjectedBlockName(
            structure::shouldShowProjectedBlockName() && target
                ? target->plan.block : nullptr
        );
        return target;
    }

    int destination() {
        int spare=-1;
        for (int i=0;i<9;++i) {
            auto const& item=p.getInventory().getItem(i);
            if (item.isNull()) return i;
            if (!stackBlock(item) || isNonBuildingHotbarItem(item) || item.mUserData) continue;
            if (spare<0 || spare==selected) spare=i;
        }
        return spare;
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
        detail::native_inventory_swap::ExchangeValidation exchangeValidation;
        reason=Stop::Material;
        auto const& want=t.merge ? p.getDimensionBlockSource().getBlock(t.plan.cell) : *t.plan.block;
        auto usable=[&](int i) {
            auto const& item=p.getInventory().getItem(i);
            auto* b=item.isNull()?nullptr:stackBlock(item);
            return b && lholo::block::placeableBaseName(b->getTypeName())
                ==lholo::block::placeableBaseName(want.getTypeName()) && swapCount(item)>0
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
            for (slot=0;slot<36;++slot) {
                if (slot==selected || !usable(slot)) continue;
                if (tested && p.getInventory().getItem(slot).getIdAux()==hand.getIdAux()) continue;
                if (compatible(slot)) break;
            }
            if (slot==36) return false;
        }
        reason=Stop::Uncertain;
        if (auto it=session.uncertain.find(t.key); it!=session.uncertain.end()) {
            if (it->second==evidence(t,slot)) return false;
            session.uncertain.erase(it);
        }
        bool const changing=slot!=selected;
        auto snapshot=evidence(t,slot);
        auto const& source=p.getInventory().getItem(slot);
        auto const blockId=swapBlockId(source);
        reason=Stop::Inventory;
        if (slot>=9) {
            int dst=destination();
            // The existing 0tick primitive verifies both live slots and the
            // single native Normal transaction before returning success.
            if (dst<0 || !owned()) return false;
            auto const& outgoing=p.getInventory().getItem(dst);
            auto const previous=swapNetIdentity(outgoing);
            bool const vacant=outgoing.isNull();
            auto const previousBlock=swapBlockId(outgoing);
            if (!tryNativePredictedSwap(p,slot,dst)) return false;
            exchangeValidation.arm();
            if (!owned()) return false;
            auto const& returned=p.getInventory().getItem(slot);
            auto const& arrived=p.getInventory().getItem(dst);
            if (trace.normals!=1 || arrived.isNull() || arrived.mUserData
                || swapBlockId(arrived)!=blockId || swapNetIdentity(arrived)!=snapshot.generation
                || arrived.getIdAux()!=snapshot.item || swapCount(arrived)!=snapshot.count
                || returned.isNull()!=vacant || (!vacant &&
                (swapNetIdentity(returned)!=previous || swapBlockId(returned)!=previousBlock))) {
                detail::native_inventory_swap::markFailed();
                return false;
            }
            swapped=true;
            slot=dst;
            session.pendingEquipment=slot;
        }
        if (!owned() || !selectActualHotbarSlot(p,slot)) return false;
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
            session.pendingEquipment=-1;
        }
        if (trace.conflict || trace.places || !owned()) return false;
        // A swap or equipment send can re-enter client code. Re-clip only
        // across that boundary, never for each unchanged held stack.
        if (changing || trace.equips) {
            auto now=p.getEyePos();
            if (eye.x!=now.x || eye.y!=now.y || eye.z!=now.z || reach!=p.getPickRange()
                || !unchanged()) return false;
            auto check=fastPick(p,eye,reach,reason,&t.hit,session.first);
            if (!check || check->key!=t.key || check->plan.block!=t.plan.block
                || !fastPredict(p,*check,slot,session.first)) return false;
        }
        exchangeValidation.complete();
        return true;
    }

    fast::FirstClick click(FastTarget const& t) const {
        if (session.first) return {};
        auto const& v=t.hit.mPos;
        auto const& at=t.plan.at;
        return {t.plan.face,v.x-at.x,v.y-at.y,v.z-at.z,p.getRotation().y,t.plan.cell.x,t.plan.cell.y,t.plan.cell.z,std::string(t.plan.block->getTypeName())};
    }

    void captureFirstClick(fast::FirstClick& click,FastTarget const& t) const {
        auto const& placed=p.getDimensionBlockSource().getBlock(t.plan.cell);
        for(std::size_t index=0;index<fast::retainedDirectionStateKeys.size();++index) {
            auto value=serializedState(placed,fast::retainedDirectionStateKeys[index].data());
            if(!value.empty())click.directionStates[index]=std::string(value);
        }
    }

    fast::Result place(FastTarget const& t) {
        using fast::Result;
        auto const& item=p.getInventory().getItem(selected);
        auto request=makeNativeBuildRequest(p,t.plan,selected,item);
        request.fastIdAux=item.getIdAux();
        auto const net=swapNetIdentity(item);
        auto const blockId=swapBlockId(item);
        auto before=evidence(t,selected);
        bool submitted;
        if (natural && natural->borrowedSlot>=0 && (swapped || selected!=natural->borrowedSlot)) {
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
        if (!submitted || trace.conflict || trace.places>1
            || !fastMatches(*t.plan.block,region.getBlock(t.plan.cell))) {
            if (trace.places || trace.conflict || submitted) {
                auto observed=evidence(t,selected);
                // A locally depleted stack does not prove a rejection.
                session.uncertain[t.key]=observed.count ? observed : before;
            }
            return Result::NoProgress;
        }
        placementState().recordLocalPlacement(t.key,GetTickCount64(),session.tick);
        ++completed;
        telemetry::count(telemetry::Event::NativeLocalConfirm);
        auto const& after=p.getInventory().getItem(selected);
        int expected=request.itemCount-(p.getPlayerGameType()==GameType::Survival);
        if (expected ? (after.isNull() || after.mUserData || swapBlockId(after)!=blockId || swapNetIdentity(after)!=net || after.getIdAux()!=request.fastIdAux || swapCount(after)!=expected)
                     : !after.isNull() && swapCount(after)!=0) return Result::Corrected;
        return Result::Applied;
    }
};

void runFastPlacement(LocalPlayer& p,fast::NaturalUse* use=nullptr) {
    if (!fast::hooksReady || !fast::held() || fastSession.active || detail::fastSend || detail::nativeDispatchInProgress()
        || !detail::native_inventory_swap::nativeSwapEnabled(p)) return;
    auto client=ll::service::getClientInstance();
    if (!client || client->getLocalPlayer()!=&p) return;
    if (!client->isInGameInputEnabled() || !client->allowPicking() || structure::isGuiVisible()
        || !placementState().enabled() || !placementState().easyMultiMode()) {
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
        fast::release();
        return;
    }
    fastSession.enter(owner,tick,gesture);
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
    if (api.completed && use) LHolo::getInstance().getSelf().getLogger().debug(
        "FAST tick={} thread={} natural={} local={} stop={} firstFace={}",tick,GetCurrentThreadId(),
        use!=nullptr,api.completed,fast::reasons[static_cast<unsigned>(stop)],
        fastSession.first ? int(fastSession.first->face) : -1);
}
