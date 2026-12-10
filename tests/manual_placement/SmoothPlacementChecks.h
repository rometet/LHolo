#pragma once
// Production-extracted executor scheduling tests. Predictor outcomes are supplied;
// this verifies retry scheduling, not native geometry or server acceptance.
inline void runSmoothPlacementChecks(Player& player) {
    int const before = checks;
    auto& state = placementState();
    Block stone;
    Block stairs;
    stairs.name = "minecraft:sulfur_brick_stairs";
    stairs.states = {{"weirdo_direction", "0"}, {"upside_down_bit", "1"}};
    stairs.mNetworkId = 701;
    for (uchar face = 0; face < 6; ++face) {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[0] = {1, 0, 64};
        aimed = ProjectionTarget{{0, 0, 0}, {0, 0, 0}, 1, &stairs, {.5f, .75f, .5f}};
        planOutcomes[0] = false;
        fixtureTime = 1000;
        tickEasyPlaceImpl(player);
        check(planned == 1 && sent.empty(),
            "failed directional plan is evaluated once without sending");
        fixtureTime = 1025;
        tickEasyPlaceImpl(player);
        check(planned == 2 && sent.empty(),
            "unchanged unsupported target retries without a negative cache");
        player.region.cells[neighborOf(BlockPos{0, 0, 0}, face)] = stone;
        planOutcomes[0] = true;
        fixtureTime = 1075;
        tickEasyPlaceImpl(player);
        check(planned == 3 && sent.size() == 1 && sent.back().time == 1075,
            "new support dispatches on the first legal tick without cache TTL");
    }
    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    player.inventory.items[0] = {1, 0, 64};
    aimed = ProjectionTarget{{0, 0, 0}, {0, 0, 0}, 1, &stairs, {.5f, .75f, .5f}};
    player.region.cells[{0, -1, 0}] = stone;
    planOutcomes[0] = false;
    fixtureTime = 2000;
    tickEasyPlaceImpl(player);
    ++player.region.cells[{0, -1, 0}].mNetworkId;
    planOutcomes[0] = true;
    fixtureTime = 2075;
    tickEasyPlaceImpl(player);
    check(planned == 2 && sent.size() == 1 && sent.back().time == 2075,
        "support state replacement also invalidates a cached failure");
    std::printf("SMOOTH_SUPPORT_CHECKS checks=%d failures=%d ready_to_dispatch_ms=0 tick_gap_ms=75 native_server=NOT_RUN\n",
        checks - before, failures);
}

inline void runSmoothTickBudgetChecks(Player& player) {
    int const before = checks;
    auto& state = placementState();
    Block stone;
    reset(player);
    check(state.claimOrdinaryPlacementTick(0), "tick zero has one placement budget");
    check(!state.claimOrdinaryPlacementTick(0), "duplicate tick zero has no second budget");
    check(state.claimOrdinaryPlacementTick(42), "a newer game tick has a fresh budget");
    check(!state.claimOrdinaryPlacementTick(41), "backward game tick cannot reopen budget");
    state.resetDimensionSession();
    check(state.claimOrdinaryPlacementTick(0), "world reset retires previous tick identity");

    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    player.inventory.items[0] = {1, 0, 64};
    fixtureGameTick = 42;
    aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0] = true;
    tickEasyPlaceImpl(player);
    check(sent.size() == 1, "ordinary tick dispatches its first legal action");
    aimed = ProjectionTarget{{1,0,0},{1,0,0},1,&stone,{1.5f,.25f,.5f}};
    planOutcomes[1] = true;
    fixtureTime = 1075;
    auto const blockedBefore = telemetry::counters().peek().count(telemetry::Event::PlacementTickBudget);
    tickEasyPlaceImpl(player);
    check(sent.size() == 1, "75ms elapsed does not permit a second action in the same game tick");
    check(telemetry::counters().peek().count(telemetry::Event::PlacementTickBudget) == blockedBefore + 1,
        "shared tick rejection has a distinct diagnostic");
    fixtureGameTick = 43;
    tickEasyPlaceImpl(player);
    check(sent.size() == 2 && sent.back().time == 1075,
        "next actual game tick dispatches without an added time delay");

    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    fixtureGameTick = 80;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{2,0,0},{2,0,0},1,&stone,{2.5f,.25f,.5f}};
    planOutcomes[2] = true;
    tickEasyPlaceImpl(player);
    check(sent.empty() && swapSent.size() == 1, "inventory exchange does not dispatch a placement");
    applySwapActions(player, true, true);
    notifySlot(player, 0, 1075);
    check(sent.size() == 1 && sent.back().time == 1075,
        "verified after-image uses the still-unused game tick budget immediately");
    aimed = ProjectionTarget{{3,0,0},{3,0,0},1,&stone,{3.5f,.25f,.5f}};
    planOutcomes[3] = true;
    fixtureTime = 1150;
    tickEasyPlaceImpl(player);
    check(sent.size() == 1, "normal tick shares the event continuation placement budget");
    fixtureGameTick = 81;
    tickEasyPlaceImpl(player);
    check(sent.size() == 2 && sent.back().time == 1150,
        "event continuation does not delay a legal action in the next game tick");

    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    gTickActive.store(true);
    auto const clientReads = fixtureClientReads;
    tickEasyPlaceImpl(player);
    check(fixtureClientReads == clientReads && sent.empty(),
        "reentrant executor returns before client access or dispatch");
    check(gTickActive.load(), "reentrant guard preserves the outer active state");
    gTickActive.store(false);
    std::printf("SMOOTH_TICK_BUDGET_CHECKS checks=%d failures=%d native_server=NOT_RUN\n", checks-before, failures);
}

// Model timestamps are explicit. The same body is run against the pre-fix
// source snapshot by tools/measure_smooth_placement.py; never a BDS benchmark.
inline void runSmoothTimingChecks(Player& player) {
    auto& state = placementState();
    Block stone;
    Block dirt = stone;
    dirt.name = "minecraft:dirt"; dirt.material = 2; dirt.mNetworkId = 2;
    for (int sample = 0; sample < 20; ++sample) {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[12] = {1,0,64};
        player.inventory.items[1] = {2,0,64};
        aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0] = true;
        tickEasyPlaceImpl(player);
        applySwapActions(player,true,true);
        auto const ready = 1051 + sample * 2;
        fixtureThreadId = 2;
        notifySlot(player,0,ready);
        fixtureThreadId = 1;
        aimed = ProjectionTarget{{1,0,0},{1,0,0},1,&dirt,{1.5f,.25f,.5f}};
        planOutcomes[1] = true;
        int selectedAt = -1;
        for (int now = 1100; now <= 1200 && sent.empty(); now += 50) {
            fixtureTime = now;
            tickEasyPlaceImpl(player);
            if (player.selected == 1 && selectedAt < 0) selectedAt = now;
        }
        check(sent.size() == 1 && sent.back().pos.x == 1,
            "modeled coalesced sweep dispatches exactly one live target");
        std::printf("SMOOTH_TIMING {\"scenario\":\"coalesced-fast-sweep\",\"sample\":%d,\"aim_to_select_ms\":%d,\"aim_to_dispatch_ms\":%lld,\"ready_to_dispatch_ms\":%lld,\"dispatch_ms\":%lld,\"server\":\"NOT_RUN\"}\n",
            sample, selectedAt - ready, static_cast<long long>(sent.back().time)-ready,
            static_cast<long long>(sent.back().time)-ready, static_cast<long long>(sent.back().time));
    }
    // Intentional break suppression remains a cell-local hard gate, including
    // preselection. An adjacent live target is not suppressed by that gate.
    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    player.inventory.items[0] = {1,0,64}; player.inventory.items[1] = {2,0,64};
    state.suppressAutoPlacement(packBlockPos({0,0,0}), 11000);
    aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&dirt,{.5f,.25f,.5f}};
    planOutcomes[0] = true;
    auto const suppressedBefore = telemetry::counters().peek().count(telemetry::Event::Suppressed);
    for (int now : {1000,1075,10999}) {
        fixtureTime = now; tickEasyPlaceImpl(player);
        check(sent.empty() && player.selected == 0 && swapSent.empty(),
            "intentional break suppression neither places nor steals the selected material");
    }
    check(telemetry::counters().peek().count(telemetry::Event::Suppressed) == suppressedBefore + 3,
        "intentional suppression counts every blocked tick independently of planning");
    fixtureTime = 11000; tickEasyPlaceImpl(player);
    check(sent.size() == 1 && sent.back().time == 11000 && player.selected == 1,
        "suppression expiry selects and dispatches on its exact first legal tick");
    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    player.inventory.items[0] = {1,0,64};
    state.suppressAutoPlacement(packBlockPos({0,0,0}), 11000);
    aimed = ProjectionTarget{{1,0,0},{1,0,0},1,&stone,{1.5f,.25f,.5f}};
    planOutcomes[1] = true;
    tickEasyPlaceImpl(player);
    check(sent.size() == 1 && sent.back().pos.x == 1,
        "a suppressed broken cell does not inhibit its adjacent crosshair target");
}
