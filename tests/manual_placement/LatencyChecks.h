#pragma once
// R14 latency/regression cases run against extracted production Easy Place
// bodies and explicit native boundary doubles. Not a server acceptance test.
inline void runLatencyChecks(Player& player) {
    auto& state=placementState();
    Block stone;
    Block piston;
    piston.name="minecraft:piston";
    piston.states={{"facing_direction","3"}};
    piston.mNetworkId=24;
    piston.material=2;
    int const before=checks;

    reset(player);
    player.selected=7;
    player.inventory.items[2]={1,0,64};
    player.inventory.items[7]={1,0,64};
    auto const direct=findItemSlot(player,stone);
    auto const preferred=findItemSlot(
        snapshotInventory(player),stone,ItemFind{7,&player.inventory.items[7]}
    );
    check(direct.slot==7 && preferred.slot==7,
        "R14 held material wins over earlier duplicate hotbar slot");
    check(findItemSlot(player,piston).slot<0,
        "R14 held priority never invents a different item id");

    // Range mode's priority must send the directly aimed ghost before
    // exploring nearby impossible direction candidates; no extra slot change.
    reset(player);state.setRangeEnabled(true);
    player.selected=7;
    player.inventory.items[2]={2,0,64};
    player.inventory.items[7]={1,0,64};
    projection::candidates={{0,0,0,&piston},{1,0,0,&piston},
        {2,0,0,&piston},{-1,0,0,&piston},{-2,0,0,&piston},
        {3,0,0,&stone}};
    aimed=ProjectionTarget{{3,0,0},{3,0,0},1,&stone,{3.5f,.25f,.5f}};
    planOutcomes[3]=true;
    tickEasyPlaceImpl(player);
    check(sent.size()==1 && sent[0].pos.x==3
        && sent[0].slot==7 && player.selected==7 && player.setSlotCalls==0,
        "R14 aimed and already-held stone sends in the first game tick");
    check(plannedCells.size()==1 && plannedCells.front()==3,
        "R14 crosshair-first avoids five costly direction candidates");
    check(projection::rangeQueries==0,
        "R15 focused block dispatch skips full radius query/sort");

    reset(player);state.setRangeEnabled(true);
    player.selected=7;
    player.inventory.items[7]={1,0,64};
    projection::candidates={{1,0,0,&stone}};
    aimed=ProjectionTarget{{3,0,0},{3,0,0},1,&stone,{3.5f,.25f,.5f}};
    planOutcomes[3]=false;
    planOutcomes[1]=true;
    tickEasyPlaceImpl(player);
    check(projection::rangeQueries==1 && sent.size()==1 && sent[0].pos.x==1,
        "R15 failed focused plan still falls back to range candidates");

    // Repeatedly failing orientation is retried on each eligible game tick;
    // a newly aimed legal cell remains immediately eligible too.
    reset(player);state.setEnabled(true);
    player.selected=0;
    player.inventory.items[0]={2,0,64};
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&piston,{.5f,.25f,.5f}};
    planOutcomes[0]=false;
    tickEasyPlaceImpl(player);
    check(planned==1 && sent.empty(),
        "R16 first impossible aimed orientation is inspected");
    fixtureTime=1050;tickEasyPlaceImpl(player);
    check(planned==2 && sent.empty(),
        "unchanged impossible orientation retries without negative-cache delay");
    aimed=ProjectionTarget{{1,0,0},{1,0,0},1,&piston,{1.5f,.25f,.5f}};
    planOutcomes[1]=true;
    tickEasyPlaceImpl(player);
    check(planned==3 && sent.size()==1 && sent.back().pos.x==1,
        "changed aimed ghost remains eligible on its first legal tick");
    reset(player);state.setEnabled(true);
    player.selected=0;player.inventory.items[0]={2,0,64};
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&piston,{.5f,.25f,.5f}};
    planOutcomes[0]=false;
    tickEasyPlaceImpl(player);
    fixtureTime=1100;tickEasyPlaceImpl(player);
    check(planned==2,
        "failed orientation remains eligible at 100ms without a cache gate");

    // R17: connectivity flags on iron bars/panes/fences are environment-owned
    // and can differ between an initial native prediction and the structure.
    // Auto/Range used to reject this forever because the fallback was Manual-
    // only. These use the actual placementPredictionMatches body, not a mock.
    for(auto name:{"minecraft:iron_bars","minecraft:glass_pane",
        "minecraft:red_stained_glass_pane","minecraft:oak_fence",
        "minecraft:copper_bars","minecraft:stone_brick_wall"}) {
        reset(player);state.setEnabled(true);
        Block ghost{.name=name,
            .states={{"minecraft:connection_north","1"},
                     {"minecraft:connection_east","0"}},
            .mNetworkId=700,.material=7};
        Block predicted=ghost;
        predicted.mNetworkId=701;
        predicted.states["minecraft:connection_north"]="0";
        predicted.states["minecraft:connection_east"]="1";
        check(placementPredictionMatches(predicted,ghost),
            "R17 native predicted connection permutations accepted in Auto");
        predicted.states["unexpected_state"]="1";
        check(!placementPredictionMatches(predicted,ghost),
            "R17 unknown serialized state remains strict");
        predicted.states.erase("unexpected_state");
        player.inventory.items[0]={7,0,64};
        useActualPlanner=true;
        suppliedPrediction=&predicted;
        player.region.cells[{0,-1,0}] = Block{};
        ProjectionTarget output;
        PlacementContext ctx{{0.5f,0.5f,0.5f},64.0f};
        check(resolveOrientedPlacementActual(
            player,player.region,ctx,{0,0,0},ghost,0,output),
            "R17 native extractor planner accepts safe connectivity state");
        check(output.block==&ghost,
            "R17 native predictor keeps correct ghost block identity");
    }
    reset(player);state.setEnabled(true);
    Block differentColor{.name="minecraft:red_stained_glass_pane",
        .states={{"minecraft:connection_east","1"}},.mNetworkId=800};
    Block otherColor=differentColor;
    otherColor.name="minecraft:blue_stained_glass_pane";
    otherColor.mNetworkId=801;
    check(!placementPredictionMatches(otherColor,differentColor),
        "R17 stained pane color identity remains strict");
    Block customBar{.name="addon:iron_bars",
        .states={{"minecraft:connection_north","1"}},.mNetworkId=802};
    Block customBarPred=customBar;
    customBarPred.states["minecraft:connection_north"]="0";
    customBarPred.mNetworkId=803;
    check(!placementPredictionMatches(customBarPred,customBar),
        "R17 arbitrary addon blocks cannot bypass strict permutations");
    Block pistonDirection{.name="minecraft:piston",
        .states={{"facing_direction","3"}},.mNetworkId=804};
    Block wrongPiston=pistonDirection;
    wrongPiston.states["facing_direction"]="2";
    wrongPiston.mNetworkId=805;
    check(!placementPredictionMatches(wrongPiston,pistonDirection),
        "R17 piston facing remains strictly validated");

    // R19: a valid aimed ghost with its material only in the backpack
    // begins the official synchronized swap immediately. Avoid spending a
    // native orientation search before the inventory exchange has applied.
    reset(player);state.setEnabled(true);
    player.selected=0;
    player.inventory.items[12]={1,0,64};
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0]=false;
    tickEasyPlaceImpl(player);
    check(swaps==1 && sent.empty() && planned==0,
        "R19 backpack-first starts official inventory swap before prediction");
    player.inventory.items[0]=player.inventory.items[12];
    player.inventory.items[12]={};
    planOutcomes[0]=true;
    fixtureTime=1050;
    tickEasyPlaceImpl(player);
    check(sent.size()==1 && sent[0].slot==0,
        "R19 after observed inventory swap places on next eligible tick");

    // A spare, non-selected hotbar slot is selected while its server swap
    // is in flight. This overlaps the two network round trips, without
    // placing anything before the inventory update is observed.
    reset(player);state.setEnabled(true);
    player.selected=4;
    player.inventory.items[4]={2,0,64}; // user's currently selected material
    player.inventory.items[12]={1,0,64}; // required stone in backpack
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0]=true;
    tickEasyPlaceImpl(player);
    check(swaps==1 && sent.empty() && player.selected==0 && player.setSlotCalls==1,
        "spare hotbar selection starts alongside real inventory swap");
    fixtureTime=1050;tickEasyPlaceImpl(player);
    check(sent.empty(),"unconfirmed empty slot never places a ghost block");
    player.inventory.items[0]=player.inventory.items[12];
    player.inventory.items[12]={};
    fixtureTime=1100;tickEasyPlaceImpl(player);
    check(sent.size()==1 && sent.back().slot==0 && player.setSlotCalls==1,
        "confirmed swap can place without a later selected-slot change");

    // A queued native rotation is NOT a failed plan and must stop this
    // tick. Otherwise a later legacy placement changes the held slot
    // and the queued AuthInput fails its strict stack/net-id validation.
    reset(player);state.setRangeEnabled(true);
    player.selected=0;
    player.inventory.items[0]={2,0,64};
    player.inventory.items[1]={1,0,64};
    projection::candidates={{0,0,0,&piston},{1,0,0,&stone}};
    planOutcomes[0]=true;
    planOutcomes[1]=true;
    queueRotationOnPlan=true;
    tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(detail::rotatedQueueCalls==1 && sent.empty()
        && player.selected==0 && plannedCells.size()==1,
        "R14 queued native input prevents a competing legacy send");
    check(!state.recentPlacementActive(packBlockPos({0,0,0}),fixtureTime),
        "R14 queued use is not falsely acknowledged or cell-locked");

    // Manual mode responds on press and on each eligible held tick for
    // distinct cells. The existing same-cell 500ms lock remains in force.
    reset(player);state.setManualMode(true);
    player.selected=4;
    player.inventory.items[4]={1,0,64};
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0]=true;
    check(state.beginManualPress(1000,state.manualInputEpoch()),
        "R14 manual first press admitted");
    tickEasyPlaceImpl(player);
    check(sent.size()==1&&sent[0].time==1000&&sent[0].slot==4 && player.setSlotCalls==0,
        "R14 manual first placement still has no artificial delay");
    aimed=ProjectionTarget{{1,0,0},{1,0,0},1,&stone,{1.5f,.25f,.5f}};
    planOutcomes[1]=true;
    fixtureGameTick=21;
    fixtureTime=1001;tickEasyPlaceImpl(player);
    check(sent.size()==2 && sent.back().time==1001 && sent.back().pos.x==1,
        "Manual held placement on another cell needs no typematic delay");
    aimed=ProjectionTarget{{2,0,0},{2,0,0},1,&stone,{2.5f,.25f,.5f}};
    planOutcomes[2]=true;
    fixtureTime=1002;tickEasyPlaceImpl(player);
    check(sent.size()==2,
        "Manual held placement still obeys one action per game tick");
    fixtureGameTick=22;tickEasyPlaceImpl(player);
    check(sent.size()==3 && sent.back().time==1002 && sent.back().pos.x==2,
        "Manual held placement proceeds on the next game tick without a time floor");
    fixtureGameTick=23;
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    fixtureTime=1499;tickEasyPlaceImpl(player);
    check(sent.size()==3, "Manual same-cell 500ms lock survives zero-wait hold");
    fixtureTime=1500;tickEasyPlaceImpl(player);
    check(sent.size()==4 && sent.back().pos.x==0,
        "Manual same-cell lock releases at 500ms");

    // Range prediction retries without negative-cache pacing; failed
    // predictions still never dispatch an invalid placement.
    reset(player);state.setRangeEnabled(true);
    player.inventory.items[0]={1,0,64};
    projection::candidates={{0,0,0,&stone}};
    planOutcomes[0]=false;
    tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(planned==1&&sent.empty(),"first failed prediction sends nothing");
    fixtureTime=1001;
    tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(planned==2&&sent.empty(),"failed prediction retries without a 150ms cache");
    planOutcomes[0]=true;
    fixtureTime=1002;
    tickRangePlaceImpl(player,makePlacementContext({}, {}, 4));
    check(planned==3&&sent.size()==1&&sent.back().time==1002,
        "newly valid prediction dispatches immediately without cache TTL");

    // Glazed terracotta (unlike plain terracotta) has four player-controlled
    // Bedrock facing_direction values. Fence gates are similarly directional;
    // ordinary fences derive all four connection flags from neighboring blocks.
    for (auto name: {"minecraft:white_glazed_terracotta",
            "minecraft:cyan_glazed_terracotta","minecraft:oak_fence_gate"}) {
        for (int from=0;from<4;++from) for (int to=0;to<4;++to) {
            reset(player);state.setEnabled(true);orientationProbe=true;
            player.rotation={17.0F,from==3?-90.F:from*90.F};
            Block solid;solid.mNetworkId=12;
            player.region.cells[{-1,0,0}]=solid;
            Block ghost;ghost.name=name;ghost.mNetworkId=20;
            bool const glazed=detail::isGlazedTerracotta(name);
            if(glazed) ghost.states={{"facing_direction",
                    std::to_string(std::array<int,4>{3,4,2,5}[to])}};
            else ghost.states={{"direction",std::to_string(to)},
                    {"open_bit","0"},{"in_wall_bit","0"}};
            ProjectionTarget target;
            check(resolveOrientedPlacementActual(player,player.region,
                makePlacementContext({}, {}, 4),{},ghost,0,target),
                "glazed/fence gate plans four directions independent of player facing");
            check(player.rotation==Vec2{17.0F,from==3?-90.F:from*90.F},
                "glazed/fence gate restores player yaw after planning");
            Block mismatched=ghost;
            mismatched.mNetworkId=21;
            if(glazed) mismatched.states["facing_direction"]="0";
            else mismatched.states["direction"]=std::to_string((to+1)%4);
            check(!placementPredictionMatches(mismatched,ghost),
                "glazed/fence gate never accepts wrong directional state");
        }
    }
    check(!detail::isGlazedTerracotta("minecraft:blue_terracotta")
        && detail::isGlazedTerracotta("minecraft:blue_glazed_terracotta"),
        "plain and glazed terracotta have different placement policies");
    for (auto name: {"minecraft:oak_fence","minecraft:nether_brick_fence",
            "minecraft:fence"}) {
        Block ghost{.name=name,.states={{"minecraft:connection_north","1"},
            {"minecraft:connection_east","0"}},.mNetworkId=60};
        Block predicted=ghost;predicted.mNetworkId=61;
        predicted.states["minecraft:connection_north"]="0";
        check(placementPredictionMatches(predicted,ghost),
            "fence neighbor-derived direction may change after placement");
        predicted.states["facing_direction"]="2";
        check(!placementPredictionMatches(predicted,ghost),
            "fence connection tolerance does not ignore arbitrary facing");
    }
    // In-flight swap may NOT be replayed before timeout. As soon as both slot
    // after-images are visible, allow next unrelated material immediately.
    reset(player);state.setEnabled(true);player.selected=0;
    Block other=stone;other.name="minecraft:dirt";other.material=2;other.mNetworkId=22;
    player.inventory.items[12]={1,0,64};
    player.inventory.items[13]={2,0,32};
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    tickEasyPlaceImpl(player);
    check(swapSent.size()==1 && swapSent[0].actions.back().slot==0
        && state.pendingInventorySwap().has_value(),
        "swap into empty selected slot and track expected two-slot receipt");
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&other,{.5f,.25f,.5f}};
    fixtureTime=1050;tickEasyPlaceImpl(player);
    check(swapSent.size()==1,"pending swap blocks duplicate even for new material");
    player.inventory.items[0]={1,0,64};
    player.inventory.items[12]={};
    fixtureTime=1060;tickEasyPlaceImpl(player);
    check(swapSent.size()==2 && swapSent[1].actions.front().slot==13
        && state.pendingInventorySwap().has_value(),
        "observed swap immediately unlocks next material before 200ms");
    reset(player);
    check(!state.pendingInventorySwap().has_value() && state.nextSwapAt()==0,
        "world reset invalidates inventory swap receipts");

    // A completed exchange must release its 200 ms retry floor immediately,
    // even when neither old after-image can corroborate it any more. Here the
    // placed one-item stack is consumed and the (formerly empty) source slot is
    // still empty, so the old lazy reconciliation waited out the stale floor
    // before starting the next material.
    reset(player);state.setEnabled(true);player.selected=0;
    Block dirt;dirt.name="minecraft:dirt";dirt.material=2;dirt.mNetworkId=22;
    player.inventory.items[12]={1,0,1};   // one stone in the backpack
    player.inventory.items[13]={2,0,64};  // dirt for the next material
    aimed=ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0]=true;
    tickEasyPlaceImpl(player);
    check(swapSent.size()==1&&sent.empty(),
        "completed-exchange scenario starts one backpack swap");
    if (swapSent.size()==1) {
        for (auto const& action : swapSent.back().actions)
            player.inventory.items.at(action.slot)=action.after;
        fixtureTime+=50; // after-image tick
        tickEasyPlaceImpl(player);
        check(sent.size()==1,
            "completed exchange places on its after-image tick");
        check(!state.pendingInventorySwap().has_value(),
            "completed exchange receipt is settled before the next material");
        // The server consumed the single placed item; the source slot is also
        // empty because the evicted stack was empty.
        player.inventory.items[0]={};
        int const nextCell=30;
        aimed=ProjectionTarget{{nextCell,0,0},{nextCell,0,0},1,&dirt,
            {static_cast<float>(nextCell)+0.5f,.25f,.5f}};
        planOutcomes[nextCell]=true;
        fixtureTime+=50; // 100 ms after the exchange began, inside the old floor
        tickEasyPlaceImpl(player);
        check(swapSent.size()==2&&swapSent.back().time==fixtureTime,
            "next material swaps immediately after a completed exchange");
    }
    reset(player);

    std::printf("EASYPLACE_R14_LATENCY_CHECKS checks=%d newFailures=%d "
                "manualDelay=0ms manualRepeat=game_tick failedRetry=0ms "
                "heldSelectedFirst=1 aimedRangePriority=1 queuedDoesNotConsumeAck=1 "
                "native_server=NOT_RUN\n",
        checks-before,failures);
}
