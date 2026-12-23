#pragma once
// Event-driven ordinary-Easy continuation regression cases. These compile the
// actual production ticket/validation/handler bodies and the actual tick body.
// The inventory packet and server apply are boundary doubles: a received packet
// is never treated as proof, and no BDS/native acceptance is claimed.
inline void applySwapActions(Player& player, bool sourceSlot, bool targetSlot) {
    if (swapSent.empty()) return;
    auto const actions = swapSent.back().actions;
    for (auto const& action : actions) {
        bool const isSource = action.slot == actions.front().slot;
        if ((isSource && sourceSlot) || (!isSource && targetSlot))
            player.inventory.items.at(action.slot) = action.after;
    }
}
inline void notifySlot(Player& player, int slot, std::uint64_t now) {
    (void)player;
    fixtureTime = now;
    lholo::place::detail::notifyInventorySlotApplied(
        static_cast<int>(ContainerID::Inventory), slot);
}
inline void runInventoryResumeChecks(Player& player) {
    auto& state = placementState();
    Block stone;
    int const before = checks;

    // The event arrives at t=1075, between the 20 Hz ticks at 1000/1050. It
    // must dispatch at 1075, not wait for a tick at 1100.
    reset(player);
    state.setEnabled(true);
    player.selected = 0;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{0, 0, 0}, {0, 0, 0}, 1, &stone, {.5f, .25f, .5f}};
    planOutcomes[0] = true;
    fixtureTime = 1000;
    tickEasyPlaceImpl(player);
    check(swapSent.size() == 1 && sent.empty() && state.pendingInventorySwap().has_value(),
        "event resume: one exchange requested and no same-tick placement");
    applySwapActions(player, true, true);
    auto const resumeStatsBefore = telemetry::counters().peek();
    auto const attemptedBefore = resumeStatsBefore.count(
        telemetry::Event::InventoryResumeAttempted);
    notifySlot(player, 0, 1075);
    check(sent.size() == 1 && sent.back().time == 1075,
        "applied-slot event dispatches at 1075 without waiting for the next tick");
    check(!state.pendingInventorySwap().has_value() && state.nextSwapAt() == 0,
        "event completion clears the receipt and its retry floor");
    check(telemetry::counters().peek().count(
              telemetry::Event::InventoryResumeAttempted) == attemptedBefore + 1,
        "resume telemetry records the bounded event attempt");
    auto const resumeStatsAfter = telemetry::counters().peek();
    check(resumeStatsAfter.count(telemetry::Event::InventoryResumeReady)
            == resumeStatsBefore.count(telemetry::Event::InventoryResumeReady) + 1
        && resumeStatsAfter.count(telemetry::Event::ResumeDispatchSent)
            == resumeStatsBefore.count(telemetry::Event::ResumeDispatchSent) + 1,
        "ready observation and pipeline dispatch have separate counters");
    check(resumeStatsAfter.count(telemetry::Event::ResumeNativeSendObserved)
            == resumeStatsBefore.count(telemetry::Event::ResumeNativeSendObserved),
        "legacy pipeline dispatch does not fabricate native send evidence");
    auto const sentAfterEvent = sent.size();
    notifySlot(player, 0, 1080);
    check(sent.size() == sentAfterEvent,
        "a duplicate inventory packet cannot place a second block");

    // A source-only image is a partial exchange. Ordinary Easy may trust the
    // target after-image, but it must never act on the source slot alone.
    reset(player);
    state.setEnabled(true);
    player.selected = 0;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{1, 0, 0}, {1, 0, 0}, 1, &stone, {1.5f, .25f, .5f}};
    planOutcomes[1] = true;
    fixtureTime = 2000;
    tickEasyPlaceImpl(player);
    auto const sourceSlot = swapSent.back().actions.front().slot;
    applySwapActions(player, true, false);
    auto const partialBefore = telemetry::counters().peek();
    notifySlot(player, static_cast<int>(sourceSlot), 2050);
    auto const partialAfter = telemetry::counters().peek();
    check(partialAfter.count(telemetry::Event::ResumePartialImage)
            == partialBefore.count(telemetry::Event::ResumePartialImage) + 1
        && partialAfter.count(telemetry::Event::InventoryResumeReady)
            == partialBefore.count(telemetry::Event::InventoryResumeReady)
        && partialAfter.count(telemetry::Event::ResumeDispatchSent)
            == partialBefore.count(telemetry::Event::ResumeDispatchSent),
        "partial after-image records its wait reason without readiness or dispatch");
    check(sent.empty() && state.pendingInventorySwap().has_value(),
        "source-only partial after-image does not authorize a placement");
    applySwapActions(player, false, true);
    notifySlot(player, 0, 2075);
    check(sent.size() == 1 && sent.back().time == 2075,
        "the later target after-image resumes the same outstanding receipt");

    // A late packet after the bounded continuation window must not revive aim.
    reset(player);
    state.setEnabled(true);
    player.selected = 0;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{2, 0, 0}, {2, 0, 0}, 1, &stone, {2.5f, .25f, .5f}};
    planOutcomes[2] = true;
    fixtureTime = 3000;
    tickEasyPlaceImpl(player);
    applySwapActions(player, true, true);
    notifySlot(player, 0, 4001);
    check(sent.empty() && !state.pendingInventorySwap().has_value(),
        "a late event past the 1000 ms ticket expiry never places");

    // Same-material sweep follows the newly ray-selected cell after proof.
    // The captured old cell is never dispatched.
    reset(player);
    state.setEnabled(true);
    player.selected = 0;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{3, 0, 0}, {3, 0, 0}, 1, &stone, {3.5f, .25f, .5f}};
    planOutcomes[3] = true;
    fixtureTime = 5000;
    tickEasyPlaceImpl(player);
    applySwapActions(player, true, true);
    aimed = ProjectionTarget{{4, 0, 0}, {4, 0, 0}, 1, &stone, {4.5f, .25f, .5f}};
    planOutcomes[4] = true;
    notifySlot(player, 0, 5075);
    check(sent.size() == 1 && sent.back().pos.x == 4 && sent.back().time == 5075,
        "same-material event re-rays and dispatches only the current cell without an extra tick");
    fixtureTime = 5100;
    tickEasyPlaceImpl(player);
    check(sent.size() == 1 && sent.back().pos.x == 4,
        "the normal next tick cannot duplicate the retargeted event placement");

    // A mode change retires the continuation ticket, even if the slot applied.
    reset(player);
    state.setEnabled(true);
    player.selected = 0;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{5, 0, 0}, {5, 0, 0}, 1, &stone, {5.5f, .25f, .5f}};
    planOutcomes[5] = true;
    fixtureTime = 6000;
    tickEasyPlaceImpl(player);
    applySwapActions(player, true, true);
    state.setPlacementMode(PlacementMode::Off);
    notifySlot(player, 0, 6075);
    check(sent.empty(),
        "mode change cancels the event continuation instead of dispatching");

    // Equal timestamp: a local/integrated apply may complete synchronously.
    reset(player);
    state.setEnabled(true);
    player.selected = 0;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{6, 0, 0}, {6, 0, 0}, 1, &stone, {6.5f, .25f, .5f}};
    planOutcomes[6] = true;
    fixtureTime = 7000;
    tickEasyPlaceImpl(player);
    applySwapActions(player, true, true);
    notifySlot(player, 0, 7000);
    check(sent.size() == 1 && sent.back().time == 7000,
        "synchronous equal-timestamp completion is eligible for same-tick dispatch");

    // Both slot images are already visible before sendInventorySwap returns:
    // the aim phase continues inside the issuing tick.
    reset(player);
    state.setEnabled(true);
    fixtureApplySwapSynchronously = true;
    player.selected = 0;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{7, 0, 0}, {7, 0, 0}, 1, &stone, {7.5f, .25f, .5f}};
    planOutcomes[7] = true;
    fixtureTime = 8000;
    tickEasyPlaceImpl(player);
    check(swapSent.size() == 1 && sent.size() == 1 && sent.back().time == 8000,
        "legitimate synchronous two-slot completion places in the issuing tick");
    check(!state.pendingInventorySwap(),
        "synchronous continuation clears the receipt immediately");

    // Target echo during send, before the notification can see a ticket.
    reset(player);
    state.setEnabled(true);
    fixtureApplySwapSynchronously=fixtureTargetEchoOnly=true;
    player.inventory.items[12]={1,0,64};
    aimed=ProjectionTarget{{7,0,0},{7,0,0},1,&stone,{7.5f,.25f,.5f}};
    planOutcomes[7]=true;
    fixtureTime=8100;
    tickEasyPlaceImpl(player);
    check(sent.size()==1 && sent.front().time==8100 && !state.pendingInventorySwap()
        && !player.inventory.items[12].isNull(),"exact target echo resumes before source echo");
    applySwapActions(player,true,false);
    notifySlot(player,12,8110);
    check(sent.size()==1 && swapSent.size()==1,"later source packet cannot replay an early target");

    // Coalesced fallback path: the event validated on a foreign thread stores
    // exactly one request; the next tick performs the same validated dispatch.
    reset(player);
    state.setEnabled(true);
    player.selected = 0;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{8, 0, 0}, {8, 0, 0}, 1, &stone, {8.5f, .25f, .5f}};
    planOutcomes[8] = true;
    fixtureTime = 9000;
    tickEasyPlaceImpl(player);
    applySwapActions(player, true, true);
    auto const ticket = state.inventoryResumeTicket();
    check(ticket.has_value()
            && state.requestInventoryResume(ticket->serial)
            && !state.requestInventoryResume(ticket->serial),
        "continuation requests coalesce to at most one pending callback");
    fixtureTime = 9050;
    tickEasyPlaceImpl(player);
    check(sent.size() == 1 && sent.back().time == 9050,
        "the coalesced request resumes on the next safe tick");

    // A packet with no applied stack is not proof; the bounded retry remains.
    reset(player);
    state.setEnabled(true);
    player.selected = 0;
    player.inventory.items[12] = {1, 0, 64};
    aimed = ProjectionTarget{{9, 0, 0}, {9, 0, 0}, 1, &stone, {9.5f, .25f, .5f}};
    planOutcomes[9] = true;
    fixtureTime = 10000;
    tickEasyPlaceImpl(player);
    notifySlot(player, 0, 10050);
    check(sent.empty() && state.pendingInventorySwap().has_value()
            && state.nextSwapAt() == 10200,
        "an unapplied packet neither places nor releases the 200 ms retry floor");
    for (int delay : {300,450,500,500}) {
        fixtureTime=state.nextSwapAt();
        tickEasyPlaceImpl(player);
        check(state.swapRetryWindow()==static_cast<unsigned>(delay)
            && state.nextSwapAt()==fixtureTime+delay && sent.empty(),
            "unconfirmed retries back off but stay bounded");
    }
    applySwapActions(player,true,true);
    notifySlot(player,0,fixtureTime+30);
    check(sent.size()==1 && !state.nextSwapAt() && state.swapRetryWindow()<500,
        "proof bypasses backoff immediately and starts recovery");

    // Exercise the actual public notification boundary. Neither foreign-thread
    // nor reentrant callbacks may look up the client before coalescing. Duplicate
    // notifications must preserve the original pending serial.
    for (int boundary = 0; boundary < 4; ++boundary) {
        reset(player);
        state.setEnabled(true);
        player.inventory.items[12] = {1, 0, 64};
        aimed = ProjectionTarget{{0, 0, 0}, {0, 0, 0}, 1, &stone, {.5f, .25f, .5f}};
        planOutcomes[0] = true;
        fixtureTime = 11000;
        tickEasyPlaceImpl(player);
        applySwapActions(player, true, true);
        auto const pending = state.inventoryResumeTicket();
        auto const reads = fixtureClientReads;
        if (boundary == 0) fixtureThreadId = 2;
        if (boundary == 1) gTickActive.store(true);
        if (boundary == 2) fixtureLifecycleRunning = false;
        if (boundary == 3) fixtureRuntimeReady = false;
        auto const reasonBefore = telemetry::counters().peek();
        notifySlot(player, 0, 11075);
        notifySlot(player, 0, 11076);
        auto const reasonAfter = telemetry::counters().peek();
        auto const reason = boundary == 0 ? telemetry::Event::ResumeForeignThread
            : boundary == 1 ? telemetry::Event::ResumeReentrant
            : boundary == 2 ? telemetry::Event::ResumeLifecycleStopped
            : telemetry::Event::ResumeRuntimeUnavailable;
        check(reasonAfter.count(reason) == reasonBefore.count(reason) + 2,
            "unsafe notifications identify their actual boundary reason");
        check(reasonAfter.count(telemetry::Event::ResumeDuplicate)
                == reasonBefore.count(telemetry::Event::ResumeDuplicate)
                    + (boundary < 2 ? 1 : 0),
            "only an already-coalesced request is counted as duplicate");
        check(reasonAfter.count(telemetry::Event::InventoryResumeReady)
                == reasonBefore.count(telemetry::Event::InventoryResumeReady)
            && reasonAfter.count(telemetry::Event::ResumeDispatchSent)
                == reasonBefore.count(telemetry::Event::ResumeDispatchSent),
            "unsafe notification never reports readiness or dispatch");
        check(fixtureClientReads == reads && sent.empty(),
            "unsafe callback boundaries perform no client lookup or dispatch");
        check(state.inventoryResumeTicket().has_value()
                && state.inventoryResumeTicket()->serial == pending->serial,
            "duplicate deferred notifications preserve the original ticket");
        fixtureThreadId = 1;gTickActive.store(false);
        fixtureLifecycleRunning = true;fixtureRuntimeReady = true;
        fixtureTime = 11100;
        tickEasyPlaceImpl(player);
        check(sent.size() == 1 && sent.back().time == 11100,
            "first safe tick revalidates and dispatches exactly once");
    }

    // A foreign-thread notification cannot touch the game. Once consumed by
    // the NORMAL tick, however, a stale ticket must not eat that tick's live
    // aim acquisition. Cover hotbar, backpack and lost-aim/manual ownership.
    for (int scenario = 0; scenario < 4; ++scenario) {
        reset(player);
        state.setEnabled(true);
        player.inventory.items[12] = {1, 0, 64};
        Block dirt = stone;
        dirt.name = "minecraft:dirt"; dirt.material = 2; dirt.mNetworkId = 2;
        player.inventory.items[scenario == 1 ? 13 : 1] = {2, 0, 64};
        aimed = ProjectionTarget{{0,0,0},{0,0,0},1,&stone,{.5f,.25f,.5f}};
        planOutcomes[0] = true;
        tickEasyPlaceImpl(player);
        applySwapActions(player, true, true);
        auto const oldSerial = state.inventoryResumeTicket()->serial;
        fixtureThreadId = 2;
        notifySlot(player, 0, 1075);
        fixtureThreadId = 1;
        if (scenario == 2) aimed.reset();
        else aimed = ProjectionTarget{{1,0,0},{1,0,0},1,&dirt,{1.5f,.25f,.5f}};
        planOutcomes[1] = true;
        if (scenario == 3) {
            // Same live target was already explicitly taken over by the user.
            auto aim = state.aimSelection();
            aim.observed = true; aim.targetCell = packBlockPos(BlockPos{1,0,0});
            aim.targetRuntimeId = dirt.mNetworkId; aim.userOwned = true;
            aim.lastSelectedSlot = player.selected;
            state.setAimSelection(aim);
        }
        fixtureTime = 1100;
        auto const beforeCurrent = sent.size();
        tickEasyPlaceImpl(player);
        check(sent.empty() || sent.back().pos.x != 0,
            "coalesced stale receipt never dispatches the old aimed cell");
        check(!state.inventoryResumeTicket() || state.inventoryResumeTicket()->serial != oldSerial,
            "coalesced stale ticket is retired at the safe tick");
        if (scenario == 0) {
            check(sent.size() == beforeCurrent + 1 && sent.back().time == 1100
                    && player.selected == 1,
                "safe normal tick selects and dispatches the live hotbar target without an extra tick");
        } else if (scenario == 1) {
            check(swapSent.size() == 2 && swapSent.back().time == 1100 && sent.empty(),
                "safe normal tick may start the live material exchange without a stale-ticket delay");
            check(state.inventoryResumeTicket() && state.pendingInventorySwap(),
                "new material keeps its own receipt and continuation ticket");
        } else if (scenario == 2) {
            check(sent.empty() && swapSent.size() == 1 && !state.aimSelection().observed,
                "lost live aim clears acquisition without hidden-cell dispatch or exchange");
        } else {
            check(sent.empty() && swapSent.size() == 1 && state.aimSelection().userOwned,
                "live user-owned selection is not stolen after retiring an old receipt");
        }
        std::printf("SMOOTH_COALESCED_TIMING scenario=%d ready=1075 first_safe_tick=1100 dispatch=%lld swaps=%zu server=NOT_RUN\n",
            scenario, sent.empty() ? -1LL : static_cast<long long>(sent.back().time), swapSent.size());
    }

    std::printf(
        "INVENTORY_EVENT_RESUME_CHECKS checks=%d newFailures=%d "
        "eventDispatch=+75ms synchronous=1 duplicate=blocked partial=blocked "
        "staleAim=blocked server=NOT_RUN\n",
        checks - before, failures);
}
