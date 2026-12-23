#pragma once
// Production-extracted tick body + controlled synchronous native-swap double.
// Local inventory after-image is supplied here: neither sender observation nor
// native build return proves remote inventory/world acceptance.
inline void runEasyMultiZeroSwapChecks(Player& player) {
    auto& state=placementState();
    Block a;
    Block b=a; b.name="minecraft:polished_blackstone_bricks";b.material=2;b.mNetworkId=2;
    int const before=checks, previousFailures=failures;
    auto setup=[&](int cap) {
        reset(player);
        detail::native_inventory_swap::failed=false;
        detail::native_inventory_swap::normalSends=0;
        fixtureNativeSwapAttempts=0;
        fixtureNativeSwapSlots.clear();
        fixtureDuringNativeSwap=nullptr;
        fixtureNativeSwapReject=false;
        fixtureNativeSwapAmbiguous=false;
        fixtureNativeSwapFault=0;
        fixtureNativeSwapReassignsNetId=true;
        fixtureNativeSwapEnabled=true;
        fixtureRealSupportForNative=true;
        state.setPlacementMode(PlacementMode::EasyMulti);
        state.setEasyPlaceMaxPerTick(cap);
        player.inventory.items[12]={1,0,4};
        player.inventory.items[13]={2,0,4};
        player.inventory.items[0]={2,0,4};
        for(int x=0;x<4;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,
                x%2==0?&a:&b,{static_cast<float>(x)+.5f,.25f,.5f}});
        }
    };
    for(unsigned mask=0;mask<16;++mask) {
        check(detail::native_inventory_swap::eligible((mask&1)!=0,(mask&2)!=0,(mask&4)!=0,(mask&8)!=0)==(mask==15),
            "production native inventory admission requires all four conditions");
    }
    // Ordinary Easy uses the same synchronous exchange before its one-placement dispatch.
    setup(1);state.setPlacementMode(PlacementMode::Easy);player.inventory.items[0]={};
    tickEasyPlaceImpl(player);
    check(fixtureNativeSwapAttempts==1&&swaps==0&&!detail::native_inventory_swap::failed,
        "ordinary Easy invokes the native exchange without a conventional swap");
    setup(1);state.setPlacementMode(PlacementMode::Easy);player.inventory.items[0]={};
    player.inventory.items[0]={2,0,4};
    fixtureDuringNativeSwap=[&]{player.view={0,0,1};};
    tickEasyPlaceImpl(player);
    check(player.selected==0 && fixtureNativeSwapAttempts==1 && !detail::native_inventory_swap::failed
        && player.inventory.items[1].key==1 && nativeSent.empty() && sent.empty(),
        "a moving view keeps the verified transfer but does not switch to the old target");
    setup(1);state.setPlacementMode(PlacementMode::Easy);player.inventory.items[0]={};
    fixtureDuringNativeSwap=[&]{state.resetWorldSession();};
    tickEasyPlaceImpl(player);
    check(nativeSent.empty()&&sent.empty()&&detail::native_inventory_swap::failed,
        "ordinary Easy rejects native exchange continuation after world reset");
    auto repeatFirstRay=[&] { aimedSequence.insert(aimedSequence.begin(),aimedSequence.front()); };
    for (auto name : {"minecraft:oak_stairs","minecraft:oak_fence","minecraft:glass_pane",
            "minecraft:oak_door","minecraft:oak_trapdoor","minecraft:glow_lichen","minecraft:piston"}) {
        setup(1);
        Block shape=a; shape.name=name;
        shape.states["multi_face_direction_bits"]="63";
        player.inventory.items[12].itemName=name;
        player.inventory.items[0]={};
        aimedSequence.front().block=&shape;
        repeatFirstRay();
        queueRotationOnPlan=true;
        tickEasyPlaceImpl(player);
        check(fixtureNativeSwapAttempts==1 && swaps==0 && player.inventory.items[12].isNull()
            && player.inventory.items[0].itemName==name && player.inventory.items[0].count==4
            && !fixtureWireOrder.empty() && fixtureWireOrder.front()==std::pair{std::string("equip"),0},
            "all building materials exchange first and announce actual destination");
        // The planner double supplies the same block as support. Wooden
        // doors and trapdoors therefore require the existing sneak queue.
        bool const sneak=shape.name=="minecraft:oak_door" || shape.name=="minecraft:oak_trapdoor";
        check(nativeSent.empty() && detail::rotatedQueueSneak==sneak && (sneak || shape.name=="minecraft:piston"
            ? detail::rotatedQueueCalls==1 && sent.empty()
            : detail::rotatedQueueCalls==0 && sent.size()==1),
            "non-native arrival continues through explicit use or rotation queue");
    }
    for (bool source : {false,true}) {
        setup(1);
        if (source) player.inventory.items[12].itemName="minecraft:firework_rocket";
        else for(int slot=0;slot<9;++slot) {
            player.inventory.items[slot]={4,0,1};
            player.inventory.items[slot].nonBuildingItem=slot!=0;
            if (!slot) player.inventory.items[slot].itemName="minecraft:firework_rocket";
        }
        tickEasyPlaceImpl(player);
        check(!fixtureNativeSwapAttempts && !swaps && nativeSent.empty(),
            "protected source or full utility hotbar forbids both exchanges");
    }
    setup(1);fixtureSwapAccess=LegacySwapAccess::Unsupported;
    tickEasyPlaceImpl(player);
    check(fixtureNativeSwapAttempts==0 && swaps==1 && state.pendingInventorySwap()
        && nativeSent.empty(),"known unsupported preflight permits one conventional receipt");
    setup(1);fixtureSwapAccess=LegacySwapAccess::Busy;
    tickEasyPlaceImpl(player);
    check(fixtureNativeSwapAttempts==0 && swaps==0 && nativeSent.empty(),
        "busy transaction cannot redirect to conventional swap");
    fixtureSwapAccess=LegacySwapAccess::Available;
    setup(2);player.inventory.items[0]={};repeatFirstRay();
    planOutcomes[0]=false;
    tickEasyPlaceImpl(player);
    check(fixtureNativeSwapAttempts==1 && planned==1 && swaps==0 && nativeSent.empty()
        && player.inventory.items[0].count==4,"failed plan after mutation cannot try another candidate");
    setup(2);player.inventory.items[0]={};repeatFirstRay();
    fixtureAfterEquipment=[&]{++player.inventory.items[0].netId;};
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && swaps==0 && fixtureNativeSwapAttempts==1,
        "equipment callback cannot substitute another generation after arrival");
    setup(4);player.inventory.items[0]={};repeatFirstRay();
    player.inventory.items[12].count=1;
    aimedSequence[2].block=&a;
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==1 && fixtureNativeSwapAttempts==1 && swaps==0,
        "exchange arrival quantity cannot reset on the next burst action");
    setup(2);player.inventory.items[0]={1,0,4};
    Block fence=b; fence.name="minecraft:oak_fence";
    aimedSequence[1].block=&fence;
    aimedSequence[2]=aimedSequence[1];
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==1 && sent.empty() && fixtureNativeSwapAttempts==1
        && player.inventory.items[1].key==2 && player.inventory.items[13].isNull(),
        "mid-burst different route retains its material without interleaving use");
    for(int cap:{1,2,4}) {
        setup(cap);
        player.inventory.items[0]={}; // first material only in backpack
        player.inventory.items[1]={2,0,4}; // later B already in hotbar
        repeatFirstRay();
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==static_cast<std::size_t>(cap)
            && sent.empty() && fixtureNativeSwapAttempts==1
            && swaps==0 && detail::native_inventory_swap::normalSends==1,
            "native first-backpack request and 1/2/4 cap stay within one tick");
        check(!nativeSent.empty() && nativeSent.front().time==1000
            && player.inventory.items[12].isNull(),
            "synchronous first-backpack before/after image precedes native place");
    }
    // The previously live-tested success contract: the exchange itself is
    // proven by the two actual slot after-images, not by any packet content.
    for(int netIds:{true,false}) {
        setup(2);
        // Material A only: slot 0 is empty and B is not in the hotbar, so the
        // single aimed ray needs exactly one native exchange and the burst
        // spends the arriving stack once.
        player.inventory.items[0]={};
        player.inventory.items[1]={};
        // Both burst rays aim at the same backpack-only material, so the one
        // exchange is immediately followed by real hotbar placements.
        aimedSequence[1].block=&a;
        aimedSequence[1].cell=aimedSequence[0].cell;
        aimedSequence[1].at=aimedSequence[0].at;
        fixtureNativeSwapReassignsNetId=netIds;
        int const sourceNet=player.inventory.items[12].netId;
        int const placesBefore=detail::nativeBurstPlaceCount();
        tickEasyPlaceImpl(player);
        int const used=fixtureNativeSwapSlots.empty()? -1 : fixtureNativeSwapSlots[0].second;
        check(nativeSent.size()==2 && swaps==0 && fixtureNativeSwapAttempts==1,
            "completed native exchange places without a conventional swap");
        // The arriving stack is placed from its real post-exchange slot and
        // identity. Whether the engine kept or reassigned its net ID, the
        // burst must accept it: only a reassignment changes the value.
        check(used>=0 && used<9 && player.inventory.items[used].key==1
            && (netIds ? player.inventory.items[used].netId!=sourceNet
                       : player.inventory.items[used].netId==sourceNet)
            && detail::nativeBurstPlaceCount()-placesBefore==1
            && detail::nativeBurstArrivalSlot()==used
            && detail::nativeBurstArrivalCount()==4,
            "engine-assigned net ID of the arriving stack is adopted, not required unchanged");
    }
    // When native sender/owner admission is unavailable, EasyMulti retains the
    // conventional receipt and must not spend a backpack item this tick.
    setup(2);player.inventory.items[0]={};fixtureNativeSwapEnabled=false;
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && fixtureNativeSwapAttempts==0
        && swaps==1 && state.pendingInventorySwap().has_value(),
        "EasyMulti without native admission uses existing deferred receipt");
    setup(2);player.inventory.items[0]={};
    state.setPlacementMode(PlacementMode::Easy);
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && sent.empty() && fixtureNativeSwapAttempts==1,
        "ordinary Easy cancels when a new cell comes under the crosshair during exchange");
    setup(2);player.inventory.items[0]={};
    state.setPlacementMode(PlacementMode::Easy);
    repeatFirstRay();
    tickEasyPlaceImpl(player);
    check(nativeSent.size()+sent.size()==1 && fixtureNativeSwapAttempts==1
        && swaps==0 && !state.pendingInventorySwap().has_value(),
        "ordinary Easy uses native exchange but retains exactly one placement");
    // B already in the hotbar; C is backpack-only after B. Slot 0 is used by A,
    // so a later exchange must choose an unused destination, or stop safely.
    setup(4);
    Block c=b;c.name="minecraft:stone_bricks";c.material=3;c.mNetworkId=3;
    player.inventory.items[0]={1,0,4};player.inventory.items[1]={2,0,4};player.inventory.items[14]={3,0,4};
    aimedSequence[2].block=&c; aimedSequence[3].block=&a;
    aimedSequence.insert(aimedSequence.begin()+3,aimedSequence[2]); // fresh ray after C exchange
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==4 && fixtureNativeSwapAttempts==1 && swaps==0,
        "hotbar to backpack to place and A-B-C-A preserve per-slot budgets");
    if(!fixtureNativeSwapSlots.empty())
        check(fixtureNativeSwapSlots[0].first==14
            && fixtureNativeSwapSlots[0].second!=0,
            "mid-burst native exchange avoids already-used destination slot");
    // Two backpack-only materials require two distinct native exchanges, with
    // each destination remaining untouched by any prior use.
    setup(4);player.inventory.items[0]={};player.inventory.items[1]={};
    repeatFirstRay();
    aimedSequence.insert(aimedSequence.begin()+3,aimedSequence[2]); // re-ray B
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==4 && fixtureNativeSwapAttempts==2
        && fixtureNativeSwapSlots.size()==2
        && fixtureNativeSwapSlots[0].second!=fixtureNativeSwapSlots[1].second
        && swaps==0,
        "two backpack materials use distinct verified exchanges without conventional swap");
    // Same material A -> B -> A is not a new inventory generation: item count
    // bounds cumulative sends from the same slot even after another material.
    setup(4);
    player.inventory.items[0]={1,0,1};player.inventory.items[1]={2,0,4};
    aimedSequence[2].block=&a; aimedSequence[3].block=&b;
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==2 && fixtureNativeSwapAttempts==0,
        "A-B-A exhausted A count cannot be replenished by changing material");
    for(bool full:{false,true}) {
        setup(1);
        if(full) for(int i=0;i<9;++i) player.inventory.items[i]={4+i,0,1};
        else player.inventory.items[0]={};
        repeatFirstRay();
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==1 && fixtureNativeSwapAttempts==1
            && swaps==0 && player.inventory.items[12].key!=1
            && fixtureNativeSwapSlots.size()==1
            && player.inventory.items[fixtureNativeSwapSlots[0].second].key==1
            && fixtureWireOrder.size()>=2
            && fixtureWireOrder[0].first=="equip"
            && fixtureWireOrder[1].first=="build",
            "free/full hotbar swaps real slot and orders equipment before native build");
    }
    // A refusal before any slot was written is not an ambiguous exchange: no
    // latch is set and the next tick may try again from real state.
    setup(2);player.inventory.items[0]={};fixtureNativeSwapReject=true;repeatFirstRay();
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && swaps==0 && swapSent.empty()
        && !state.pendingInventorySwap().has_value()
        && !detail::native_inventory_swap::failed,
        "pre-mutation native refusal never falls back and never latches");
    // The refusal never wrote a slot, so the next eligible tick (after the
    // established swap back-off) retries from real inventory and places: a
    // pre-mutation refusal is not an ambiguous exchange.
    fixtureNativeSwapReject=false;
    fixtureTime=1000+200;
    aimedSequence.clear();
    aimedSequence.push_back(ProjectionTarget{{0,0,0},{0,0,0},1,&a,{.5f,.25f,.5f}});
    aimedSequence.push_back(aimedSequence.front());
    tickEasyPlaceImpl(player);
    check(!detail::native_inventory_swap::failed && fixtureNativeSwapAttempts==2
        && !nativeSent.empty() && swaps==0,
        "pre-mutation refusal recovery retries and places on the next eligible tick");
    // A written exchange whose result is not verified IS ambiguous.
    setup(4);player.inventory.items[0]={};fixtureNativeSwapAmbiguous=true;repeatFirstRay();
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && swaps==0 && swapSent.empty()
        && !state.pendingInventorySwap().has_value()
        && detail::native_inventory_swap::failed,
        "written but unverified exchange latches and never falls back");
    fixtureNativeSwapAmbiguous=false;
    fixtureTime=1050;
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && fixtureNativeSwapAttempts==1,
        "ambiguous native-swap failure latch prevents automatic retry");
    for(int failure=0;failure<2;++failure) {
        setup(4);player.inventory.items[0]={};
        if(failure==0) fixtureDuringNativeSwap=[&]{state.resetWorldSession();};
        if(failure==1) fixtureDuringNativeSwap=[&]{player.selected=4;};
        repeatFirstRay();
        tickEasyPlaceImpl(player);
        check(nativeSent.empty() && swaps==0
            && !state.pendingInventorySwap().has_value(),
            "session or selection reentry inside the exchange never authorizes placement");
    }
    // The prior success contract stays the only gate: a missing/extra normal
    // transaction, or an after-image whose real item type, count or user data
    // differs, is uncertain and stops further inventory mutation.
    for(int fault:{1,2,3,4,5}) {
        setup(2);player.inventory.items[0]={};repeatFirstRay();
        fixtureNativeSwapFault=fault;
        tickEasyPlaceImpl(player);
        check(nativeSent.empty() && swaps==0 && swapSent.empty()
            && detail::native_inventory_swap::failed
            && fixtureNativeSwapAttempts==1,
            "missing/extra send or item/count/user-data mismatch stops placement");
    }
    // Dependent support: supplied local world update is an insufficient ACK
    // when a second cell relies on the first locally submitted cell.
    setup(2);fixtureDependentSupport=true;
    player.inventory.items[0]={};nativeBuildAppliesLocally=true;
    nativeBuildPlacedBlock=&a;nativeBuildEmitsPacket=true;
    aimedSequence[1].block=&a;
    repeatFirstRay();
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==2 && swaps==0,
        "dependent support uses native local proof without traditional exchange");
    setup(2);fixtureDependentSupport=true;player.inventory.items[0]={};
    aimedSequence[1].block=&a;repeatFirstRay();
    nativeBuildEmitsPacket=true;
    tickEasyPlaceImpl(player);
    check(nativeSent.size()==1 && swaps==0,
        "no local native support update cannot start dependent use");
    // Local post-send depletion cannot be repaired by a speculative new
    // inventory generation; another cell must wait for actual material.
    setup(4);player.inventory.items[0]={1,0,2};player.inventory.items[1]={2,0,4};
    fixtureAfterNativeBuild=[&]{player.inventory.items[0].count=0;};
    tickEasyPlaceImpl(player);
    check(nativeSent.size()<=2 && swaps==0,
        "count depletion during callback cannot place later A without image");
    // Equipment callbacks are allowed to reenter and change the inventory.
    // The selected post-swap item must be rechecked before the native build.
    setup(1);player.inventory.items[0]={};repeatFirstRay();
    fixtureAfterEquipment=[&]{player.inventory.items[0].userData="replaced-by-owner";};
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && swaps==0 && fixtureNativeSwapAttempts==1,
        "equipment callback replacement cannot dispatch the pre-callback stack");
    setup(1);player.inventory.items[0]={};repeatFirstRay();
    fixtureAfterEquipment=[&]{player.inventory.items[0].count=0;};
    tickEasyPlaceImpl(player);
    check(nativeSent.empty() && swaps==0 && fixtureNativeSwapAttempts==1,
        "equipment callback depletion aborts post-swap native build");
    for(int interruption=0;interruption<3;++interruption) {
        setup(2);player.inventory.items[0]={};repeatFirstRay();
        fixtureDuringNativeSwap=[&,interruption]{
            if(interruption==0) state.setPlacementMode(PlacementMode::Easy);
            if(interruption==1) fixtureClient.inputEnabled=false;
            if(interruption==2) state.resetWorldSession();
        };
        tickEasyPlaceImpl(player);
        check(nativeSent.empty() && swaps==0 && detail::native_inventory_swap::failed,
            "native-swap callback mode input or session reentry fails closed");
    }
    for(int interruption=0;interruption<3;++interruption) {
        setup(2);player.inventory.items[0]={};repeatFirstRay();
        fixtureDuringNativeSwap=[&,interruption]{
            if(interruption==0) player.view={0,0,0};
            if(interruption==1) fixtureClient.player=nullptr;
            if(interruption==2) state.cancelManualPress();
        };
        tickEasyPlaceImpl(player);
        check(nativeSent.empty() && swaps==0 && fixtureNativeSwapAttempts==1,
            "native callback invalid ray owner or input epoch cannot submit stale cell");
    }
    for(int cap:{1,2,4}) {
        setup(cap);
        player.inventory.items[0]={1,0,16};
        player.inventory.items[1]={2,0,16};
        player.reach=12; // all eight supplied independent cells remain reachable
        for(int x=4;x<8;++x) {
            planOutcomes[x]=true;
            aimedSequence.push_back(ProjectionTarget{{x,0,0},{x,0,0},1,
                x%2==0?&a:&b,{static_cast<float>(x)+.5f,.25f,.5f}});
        }
        fixtureGameTick=200; // simulation tick identity, independent of wall clock
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==static_cast<std::size_t>(cap),
            "first genuine tick obeys configured 1/2/4 native cap");
        fixtureTime=1025; // elapsed wall time cannot mint a new game tick
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==static_cast<std::size_t>(cap)
            && fixtureNativeSwapAttempts==0,
            "reentrant call in the same genuine tick cannot reset native cap");
        // The supplied ray sequence advances even on a budget-rejected hook;
        // re-present that unplaced cell to model the unchanged game view.
        aimedSequenceIndex=static_cast<std::size_t>(cap);
        fixtureGameTick=201;fixtureTime=1050;
        tickEasyPlaceImpl(player);
        check(nativeSent.size()==static_cast<std::size_t>(2*cap)
            && swaps==0,
            "new genuine tick admits another bounded 1/2/4 action set");
    }
    reset(player);
    std::printf("COVERAGE {\"suite\":\"easy-multi-native-zero-swap\",\"checks\":%d,\"failures\":%d,\"scope\":\"offline extracted tick body + native swap double; BDS not run\"}\n",
        checks-before,failures-previousFailures);
}
