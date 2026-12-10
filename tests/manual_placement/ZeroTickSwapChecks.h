#pragma once
// Production-extracted validation and dispatch with inventory/network doubles.
// These tests do not establish native atomic prediction or server acceptance.
inline telemetry::SwapPhaseRow swapTraceRow(std::uint64_t serial) {
    for (auto const& row : telemetry::swapPhases().drain())
        if (row.serial == serial) return row;
    return {};
}
inline void runZeroTickSwapChecks(Player& player) {
    auto& state = placementState();
    Block stone;
    Block other = stone; other.mNetworkId = 99;
    int const before = checks;
    int const failuresBefore = failures;
    for (int mismatch = 0; mismatch < 8; ++mismatch) {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[12] = {1,0,64};
        player.inventory.items[12].mBlock = &stone;
        player.inventory.items[12].netId = 73;
        player.inventory.items[12].userData = "original-data";
        aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0] = true;
        tickEasyPlaceImpl(player);
        auto const receipt = state.pendingInventorySwap();
        check(receipt.has_value(), "identity case starts a real fixture swap request");
        if (!receipt) continue;
        applySwapActions(player,true,true);
        auto& target = player.inventory.items.at(receipt->targetSlot);
        switch (mismatch) {
        case 0: target.count = 0; break;
        case 1: target.count = 63; break;
        case 2: target.count = 65; break;
        case 3: target.aux = 1; break;
        case 4: target.key = 2; break;
        case 5: target.mBlock = &other; break;
        case 6: target.userData = "different-data"; break;
        case 7: target.netId = 74; break;
        }
        notifySlot(player,receipt->targetSlot,1075);
        auto row = swapTraceRow(receipt->serial);
        check(sent.empty() && nativeSent.empty() && state.pendingInventorySwap().has_value(),
            "incomplete or mismatching target cannot authorize event dispatch");
        check(state.nextSwapAt() == 1200
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Ready)] == 0,
            "failed exact proof preserves retry floor and reports no ready phase");
        applySwapActions(player,true,true);
        notifySlot(player,receipt->targetSlot,1080);
        row = swapTraceRow(receipt->serial);
        check(sent.size() == 1 && sent.back().time == 1080,
            "later exact identity completes the same request exactly once");
        check(row.at[static_cast<unsigned>(telemetry::SwapPhase::Ready)] == 1080
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Dispatch)] == 1080
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Send)] == 1080,
            "ready dispatch and observed legacy send share the correct request");
        notifySlot(player,receipt->targetSlot,1081);
        check(sent.size() == 1, "duplicate corrected image cannot dispatch again");
    }
    // Missing identity must fail closed even when aux and quantity match.
    reset(player);
    player.inventory.items[12] = {1,0,64};
    auto missing = makeSwapReceipt(12,0,player.inventory.items[12],player.inventory.items[0],1000);
    player.inventory.items[0] = player.inventory.items[12];
    missing.exactIdentityCaptured = false;
    check(!exactResumeTarget(player,missing,1075),
        "missing captured identity cannot authorize exact continuation");
    check(!exactResumeTarget(player,missing,999),
        "missing identity or a timestamp before issuance never proves completion");

    // A changed net ID is not invented or accepted by the fast path. The normal
    // tick retains its existing live-inventory reconciliation and uses that ID.
    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    player.inventory.items[12] = {1,0,64};
    player.inventory.items[12].netId = 73;
    aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0] = true;
    tickEasyPlaceImpl(player);
    auto receipt = state.pendingInventorySwap();
    check(receipt.has_value(), "net-change fallback request exists");
    if (receipt) {
        applySwapActions(player,true,true);
        player.inventory.items.at(receipt->targetSlot).netId = 74;
        notifySlot(player,receipt->targetSlot,1075);
        check(sent.empty(), "unexplained net reassignment defers event continuation");
        fixtureTime = 1100; tickEasyPlaceImpl(player);
        check(sent.size() == 1 && sent.back().item.netId == 74,
            "ordinary fallback uses the actual current stack without rewriting its ID");
        auto const row = swapTraceRow(receipt->serial);
        check(row.at[static_cast<unsigned>(telemetry::SwapPhase::Send)] == 0,
            "unproven ordinary fallback is not mislabeled as exact event completion");
    }
    // A different material cannot be acquired from a direct inventory callback.
    // The following ordinary tick still processes the current aim immediately.
    for (bool backpack : {false,true}) {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        Block dirt = stone;
        dirt.name = "minecraft:dirt"; dirt.material = 2; dirt.mNetworkId = 2;
        player.inventory.items[12] = {1,0,64};
        player.inventory.items[backpack ? 13 : 1] = {2,0,64};
        aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0] = true;
        tickEasyPlaceImpl(player);
        auto const old = state.pendingInventorySwap();
        check(old.has_value(), "different-material case has an outstanding exchange");
        if (!old) continue;
        applySwapActions(player,true,true);
        aimed = ProjectionTarget{{1,0,0},{1,0,0},1,&dirt,{1.5f,.25f,.5f}};
        planOutcomes[1] = true;
        notifySlot(player,old->targetSlot,1075);
        check(sent.empty() && nativeSent.empty() && swapSent.size() == 1,
            "direct event neither dispatches another material nor initiates its swap");
        fixtureTime = 1100; tickEasyPlaceImpl(player);
        check(backpack
            ? sent.empty() && swapSent.size() == 2 && swapSent.back().time == 1100
            : sent.size() == 1 && sent.back().pos.x == 1 && sent.back().time == 1100,
            "ordinary fallback handles the latest different material without an extra tick");
        auto const row = swapTraceRow(old->serial);
        check(row.at[static_cast<unsigned>(telemetry::SwapPhase::Dispatch)] == 0
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Send)] == 0,
            "retired exchange serial never labels the unrelated live-aim action");
    }
    // Changes of owner, input, world or mode invalidate a delayed event.
    for (int interruption = 0; interruption < 8; ++interruption) {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[12] = {1,0,64};
        aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0] = true;
        tickEasyPlaceImpl(player);
        auto const old = state.pendingInventorySwap();
        check(old.has_value(), "interruption case has an outstanding exchange");
        if (!old) continue;
        applySwapActions(player,true,true);
        switch (interruption) {
        case 0: player.selected = (player.selected + 1) % 9; break;
        case 1: state.cancelManualPress(); break;
        case 2: state.resetWorldSession(); break;
        case 3: state.resetDimensionSession(); break;
        case 4: state.setPlacementMode(PlacementMode::Manual); break;
        case 5: fixtureClient.inputEnabled = false; break;
        case 6: fixtureGui = true; break;
        case 7: fixtureClient.player = nullptr; break;
        }
        notifySlot(player,old->targetSlot,1075);
        auto const row = swapTraceRow(old->serial);
        check(sent.empty() && nativeSent.empty() && swapSent.size() == 1,
            "owner world mode or input invalidation prevents event placement");
        check(row.at[static_cast<unsigned>(telemetry::SwapPhase::Send)] == 0,
            "invalidated event never reports a correlated send");
    }
    // An equipment callback may replace an otherwise matching stack after
    // readiness. Final exact validation must catch this before dispatch.
    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    player.inventory.items[12] = {1,0,64};
    aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0] = true;
    tickEasyPlaceImpl(player);
    auto const equipmentReceipt = state.pendingInventorySwap();
    check(equipmentReceipt.has_value(), "equipment race has an outstanding exchange");
    if (equipmentReceipt) {
        applySwapActions(player,true,true);
        auto aim = state.aimSelection();
        aim.selectedSlot = equipmentReceipt->targetSlot;
        aim.selectedAux = 0;
        aim.equipmentPending = true;
        state.setAimSelection(aim);
        bool changedDuringEquipment = false;
        fixtureAfterEquipment = [&] {
            changedDuringEquipment = true;
            player.inventory.items.at(equipmentReceipt->targetSlot).userData = "replaced-after-ready";
        };
        notifySlot(player,equipmentReceipt->targetSlot,1075);
        check(changedDuringEquipment && sent.empty() && nativeSent.empty(),
            "final exact proof rejects a stack changed during equipment notification");
        auto const row = swapTraceRow(equipmentReceipt->serial);
        check(row.at[static_cast<unsigned>(telemetry::SwapPhase::Ready)] == 1075
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Dispatch)] == 0,
            "readiness does not fabricate a later dispatch when the stack changes");
        fixtureAfterEquipment = nullptr;
    }
    // A ready event dispatches immediately without a send floor. Keep timing
    // correlated to this live aim, then retire it before another cell.
    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    player.inventory.items[12] = {1,0,64};
    aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0] = true;
    tickEasyPlaceImpl(player);
    auto const deferredReceipt = state.pendingInventorySwap();
    check(deferredReceipt.has_value(), "zero-wait event starts an exchange");
    if (deferredReceipt) {
        applySwapActions(player,true,true);
        notifySlot(player,deferredReceipt->targetSlot,1075);
        auto row = swapTraceRow(deferredReceipt->serial);
        check(sent.size() == 1 && sent.back().time == 1075
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Ready)] == 1075
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Dispatch)] == 1075
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Send)] == 1075,
            "verified event dispatches immediately with correlated phase timestamps");
        check(!state.aimSelection().swapTrace,
            "completed dispatch retires aim timing context");
        aimed = ProjectionTarget{{1,0,0},{1,0,0},1,&stone,{1.5f,.25f,.5f}};
        planOutcomes[1] = true;
        fixtureTime = 1076; tickEasyPlaceImpl(player);
        check(sent.size() == 1,
            "next cell cannot bypass one-placement-per-game-tick budget");
        fixtureTime = 1100; tickEasyPlaceImpl(player);
        row = swapTraceRow(deferredReceipt->serial);
        check(sent.size() == 2 && sent.back().pos.x == 1
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Send)] == 1075
            && !state.aimSelection().swapTrace && tSwapTraceSerial == 0,
            "later ordinary action cannot inherit the completed request trace");
    }
    // Without a usable event hook the ordinary tick still correlates an exact
    // observed stack, while keeping its established reconciliation behavior.
    reset(player);
    state.setPlacementMode(PlacementMode::Easy);
    player.inventory.items[12] = {1,0,64};
    aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
    planOutcomes[0] = true;
    tickEasyPlaceImpl(player);
    auto const fallbackReceipt = state.pendingInventorySwap();
    check(fallbackReceipt.has_value(), "ordinary fallback starts an exchange");
    if (fallbackReceipt) {
        applySwapActions(player,true,true);
        fixtureTime = 1100; tickEasyPlaceImpl(player);
        auto const row = swapTraceRow(fallbackReceipt->serial);
        check(sent.size() == 1 && sent.back().time == 1100
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Ready)] == 1100
            && row.at[static_cast<unsigned>(telemetry::SwapPhase::Send)] == 1100,
            "ordinary exact-image fallback records its own observed readiness and send");
        check(!state.aimSelection().swapTrace && tSwapTraceSerial == 0,
            "ordinary fallback leaves no stale thread or aim correlation");
    }
    // A superseded trace slot cannot be changed by a late queued result.
    telemetry::SwapPhases bounded;
    bounded.begin(1,1000,12,0);
    bounded.begin(9,1100,13,1);
    bounded.mark(1,telemetry::SwapPhase::Send,1200);
    auto rows = bounded.drain();
    check(rows[1].serial == 9
        && rows[1].at[static_cast<unsigned>(telemetry::SwapPhase::Send)] == 0,
        "late results cannot contaminate a reused bounded trace row");
    bounded.mark(9,telemetry::SwapPhase::Send,1099);
    rows = bounded.drain();
    check(rows[1].at[static_cast<unsigned>(telemetry::SwapPhase::Send)] == 0,
        "phase timestamps before issuance are rejected");
    std::printf("ZERO_TICK_SWAP_CHECKS checks=%d newFailures=%d native_atomic=NOT_RUN server=NOT_RUN\n",
        checks-before,failures-failuresBefore);
}
