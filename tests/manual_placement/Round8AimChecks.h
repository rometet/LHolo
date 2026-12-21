#pragma once
// Round 8: offline measurement of crosshair-target -> selected-held-item
// latency for ordinary Easy Place.
//
// The extracted production tick body runs unchanged against the explicit
// offline boundary doubles. The echo model applies a swap after-image after a
// configurable delay. This is NOT BDS/server acceptance, native prediction or
// item-consumption evidence; every timeline below is a local game-tick model.
#include <algorithm>
#include <cstdio>
#include <vector>

namespace r8qa {

struct Samples {
    std::vector<int> aimSelectMs;
    std::vector<int> aimDispatchMs;
    std::vector<int> requestMs;
    std::vector<int> receiptMs;
    std::vector<int> requestToReceiptMs;
    std::vector<int> receiptToSelectMs;
    std::vector<int> selectMs;
    std::vector<int> dispatchMs;
    std::vector<int> selectToDispatchMs;
};

int percentile(std::vector<int> values, double fraction) {
    if (values.empty()) return -1;
    std::sort(values.begin(), values.end());
    std::size_t index = static_cast<std::size_t>(
        fraction * static_cast<double>(values.size()));
    if (index >= values.size()) index = values.size() - 1;
    return values[index];
}

void printTimeline(
    char const* scenario, int target, int aimSelect, int aimDispatch,
    int request, int receipt, int select, int dispatch
) {
    int const selectToDispatch = (select >= 0 && dispatch >= 0) ? dispatch - select : -1;
    std::printf(
        "R8_AIM_TIMELINE {\"scenario\":\"%s\",\"target\":%d,"
        "\"aim_to_select_ms\":%d,\"aim_to_dispatch_ms\":%d,"
        "\"request_ms\":%d,\"receipt_ms\":%d,"
        "\"receipt_to_select_ms\":%d,\"select_to_dispatch_ms\":%d,"
        "\"dispatch_ms\":%d,\"server\":\"offline-echo-model\","
        "\"sampling\":\"20Hz_game_tick\"}\n",
        scenario, target, aimSelect, aimDispatch, request, receipt,
        (request >= 0 && receipt >= 0 && select >= 0) ? select - receipt : -1,
        selectToDispatch, dispatch);
}

void printQuantiles(char const* scenario, Samples const& samples) {
    std::printf(
        "R8_AIM_QUANTILES {\"scenario\":\"%s\",\"n\":%d,"
        "\"aim_to_select_ms_p50\":%d,\"aim_to_select_ms_p95\":%d,"
        "\"aim_to_dispatch_ms_p50\":%d,\"aim_to_dispatch_ms_p95\":%d,"
        "\"request_to_receipt_ms_p50\":%d,\"request_to_receipt_ms_p95\":%d,"
        "\"receipt_to_select_ms_p50\":%d,\"receipt_to_select_ms_p95\":%d,"
        "\"select_to_dispatch_ms_p50\":%d,\"select_to_dispatch_ms_p95\":%d,"
        "\"sampling\":\"20Hz_game_tick\",\"server\":\"offline-echo-model\"}\n",
        scenario, static_cast<int>(samples.aimSelectMs.size()),
        percentile(samples.aimSelectMs, 0.50), percentile(samples.aimSelectMs, 0.95),
        percentile(samples.aimDispatchMs, 0.50), percentile(samples.aimDispatchMs, 0.95),
        percentile(samples.requestToReceiptMs, 0.50),
        percentile(samples.requestToReceiptMs, 0.95),
        percentile(samples.receiptToSelectMs, 0.50),
        percentile(samples.receiptToSelectMs, 0.95),
        percentile(samples.selectToDispatchMs, 0.50),
        percentile(samples.selectToDispatchMs, 0.95));
}

void applySwapEcho(Player& player, SwapSent const& swap) {
    for (auto const& action : swap.actions)
        player.inventory.items.at(action.slot) = action.after;
}

inline void runRound8AimChecks(Player& player) {
    int const before = checks;
    auto& state = placementState();
    Block stone;
    Block dirt;
    dirt.name = "minecraft:dirt";
    dirt.material = 2;
    dirt.mNetworkId = 22;
    Block slab;
    slab.name = "minecraft:stone_slab";
    slab.states = {{"minecraft:vertical_half", "bottom"}};
    slab.mNetworkId = 31;
    slab.material = 4;

    // A. A legal hotbar aim selects and dispatches on its first eligible tick.
    // Do not reintroduce the historical 40ms send floor.
    {
        Samples samples;
        for (int i = 0; i < 8; ++i) {
            reset(player);
            state.setPlacementMode(PlacementMode::Easy);
            player.selected = 0;
            player.inventory.items[0] = {2, 0, 64};  // dirt held
            player.inventory.items[3] = {1, 0, 64};  // stone available
            int const cell = 5000 + i * 4;
            aimed = ProjectionTarget{{cell, 0, 0}, {cell, 0, 0}, 1, &stone,
                {static_cast<float>(cell) + 0.5f, 0.25f, 0.5f}};
            planOutcomes[cell] = true;
            std::uint64_t const t0 = fixtureTime;
            int select = -1;
            int dispatch = -1;
            for (int step = 0; step < 6; ++step) {
                if (step > 0) fixtureTime += 50;
                tickEasyPlaceImpl(player);
                if (select < 0 && player.selected == 3)
                    select = static_cast<int>(fixtureTime - t0);
                if (dispatch < 0 && !sent.empty())
                    dispatch = static_cast<int>(fixtureTime - t0);
                if (select >= 0 && dispatch >= 0) break;
            }
            if (i == 0) {
                check(select == 0,
                    "R8 zero-wait hotbar: the aimed material is selected on the first eligible tick");
                check(dispatch == 0,
                    "zero-wait hotbar: legal placement dispatches on first aim tick");
                check(fixtureWireOrder == std::vector<std::pair<std::string, int>>(
                        {{"equip", 3}, {"send", 3}}),
                    "R8 zero-wait hotbar: one equipment announcement precedes the legacy send");
                check(player.setSlotCalls == 1,
                    "R8 zero-wait hotbar: the first-tick selection occurs exactly once");
                check(sent.size() == 1 && sent[0].slot == 3,
                    "R8 zero-wait hotbar: exactly one placement uses the preselected real slot");
            }
            printTimeline("zero-wait-hotbar", i, select, dispatch,
                -1, -1, select, dispatch);
            samples.aimSelectMs.push_back(select);
            samples.aimDispatchMs.push_back(dispatch);
        }
        printQuantiles("zero-wait-hotbar", samples);
        check(percentile(samples.aimSelectMs, 0.95) == 0,
            "R8 zero-wait hotbar: p95 aim->selected is zero game ticks");
    }

    // B. A failed orientation plan still selects the material and retries
    // each eligible tick; no negative cache delays a newly legal plan.
    {
        Samples samples;
        for (int i = 0; i < 8; ++i) {
            reset(player);
            state.setPlacementMode(PlacementMode::Easy);
            player.selected = 0;
            player.inventory.items[0] = {2, 0, 64};  // dirt held
            player.inventory.items[4] = {4, 0, 64};  // slab available
            int const cell = 5200 + i * 4;
            aimed = ProjectionTarget{{cell, 0, 0}, {cell, 0, 0}, 1, &slab,
                {static_cast<float>(cell) + 0.5f, 0.25f, 0.5f}};
            planOutcomes[cell] = false;
            std::uint64_t const t0 = fixtureTime;
            int select = -1;
            int dispatch = -1;
            for (int step = 0; step < 6; ++step) {
                if (step > 0) fixtureTime += 50;
                if (step == 1) planOutcomes[cell] = true;  // next eligible game tick
                tickEasyPlaceImpl(player);
                if (select < 0 && player.selected == 4)
                    select = static_cast<int>(fixtureTime - t0);
                if (dispatch < 0 && !sent.empty())
                    dispatch = static_cast<int>(fixtureTime - t0);
                if (select >= 0 && dispatch >= 0) break;
            }
            if (i == 0) {
                check(select == 0,
                    "R8 failed plan: the aimed material is selected before orientation planning");
                check(dispatch == 50,
                    "zero-wait plan: newly valid slab dispatches next eligible tick");
                check(player.setSlotCalls == 1,
                    "R8 failed plan: retries do not reselect or revert the item");
                check(sent.size() == 1 && sent[0].slot == 4,
                    "R8 failed plan: the eventual placement uses the selected real stack");
            }
            printTimeline("failed-plan-slab", i, select, dispatch,
                -1, -1, select, dispatch);
            samples.aimSelectMs.push_back(select);
            samples.aimDispatchMs.push_back(dispatch);
        }
        printQuantiles("failed-plan-slab", samples);
        check(percentile(samples.aimSelectMs, 0.95) == 0,
            "R8 failed plan: p95 aim->selected is zero game ticks");
    }

    // C. Backpack material starts exchange on the first observed aim tick.
    // Placement still waits for the modelled server after-image.
    {
        Samples samples;
        for (int i = 0; i < 6; ++i) {
            reset(player);
            state.setPlacementMode(PlacementMode::Easy);
            player.selected = 0;
            for (int slot = 0; slot < 9; ++slot)
                player.inventory.items[slot] = {40 + slot, 0, 64};
            player.inventory.items[12] = {2, 0, 64};  // dirt only in backpack
            int const cell = 5400 + i * 4;
            aimed = ProjectionTarget{{cell, 0, 0}, {cell, 0, 0}, 1, &dirt,
                {static_cast<float>(cell) + 0.5f, 0.25f, 0.5f}};
            planOutcomes[cell] = true;
            std::uint64_t const t0 = fixtureTime;
            int request = -1, receipt = -1, select = -1, dispatch = -1;
            int targetSlot = -1;
            std::size_t applied = 0;
            for (int step = 0; step < 10; ++step) {
                if (step > 0) fixtureTime += 50;
                while (applied < swapSent.size()
                    && fixtureTime >= swapSent[applied].time + 100) {
                    applySwapEcho(player, swapSent[applied]);
                    if (receipt < 0)
                        receipt = static_cast<int>(fixtureTime - t0);
                    ++applied;
                }
                tickEasyPlaceImpl(player);
                if (request < 0 && !swapSent.empty()) {
                    request = static_cast<int>(swapSent.front().time - t0);
                    targetSlot = static_cast<int>(swapSent.front().actions.back().slot);
                }
                if (select < 0 && targetSlot >= 0 && player.selected == targetSlot)
                    select = static_cast<int>(fixtureTime - t0);
                if (dispatch < 0 && !sent.empty())
                    dispatch = static_cast<int>(fixtureTime - t0);
                if (dispatch >= 0) break;
            }
            if (i == 0) {
                check(request == 0,
                    "R8 backpack: the exchange starts on the first aim tick without a send floor");
                check(receipt == 100,
                    "R8 backpack: the modelled after-image arrives at the configured delay");
                check(select == 100 && dispatch == 100,
                    "R8 backpack: selection and dispatch occur on the receipt tick, not a tick later");
                check(sent.size() == 1 && sent[0].slot == targetSlot,
                    "R8 backpack: the placement uses the swapped-in real slot");
                check(swapSent.size() == 1,
                    "R8 backpack: no duplicate exchange before the retry floor");
            }
            printTimeline("backpack-echo100-zero-wait", i, select, dispatch,
                request, receipt, select, dispatch);
            samples.aimSelectMs.push_back(select);
            samples.aimDispatchMs.push_back(dispatch);
            samples.requestMs.push_back(request);
            samples.receiptMs.push_back(receipt);
            samples.requestToReceiptMs.push_back(receipt - request);
            samples.receiptToSelectMs.push_back(select - receipt);
            samples.selectMs.push_back(select);
            samples.dispatchMs.push_back(dispatch);
            samples.selectToDispatchMs.push_back(dispatch - select);
        }
        printQuantiles("backpack-echo100-zero-wait", samples);
        check(percentile(samples.aimSelectMs, 0.95) == 100,
            "R8 backpack: p95 aim->selected is bounded by the modelled after-image");
    }

    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.selected=0;
        player.inventory.items[2]={1,0,1};
        player.inventory.items[5]={1,0,48};
        player.inventory.items[12]={1,0,64};
        check(findItemSlot(player,stone).slot==5,"prefer fuller hotbar stack over refill and backpack");
        player.selected=2;
        check(findItemSlot(player,stone).slot==2,"do not switch away from a usable hand");
    }
    for(int source:{2,12}) {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[source]={1,0,12};
        player.inventory.items[source].mBlock=&stone;
        aimed=ProjectionTarget{{22,0,0},{22,0,0},1,&stone,{22.5f,.25f,.5f}};
        planOutcomes[22]=false;
        tickEasyPlaceImpl(player);
        check(player.selected==0 && swapSent.empty() && sent.empty() && planned==1,
            "impossible placement does not switch slots or exchange inventory");
        planOutcomes[22]=true;
        fixtureTime+=50;
        tickEasyPlaceImpl(player);
        check(source==2 ? sent.size()==1 : swapSent.size()==1,
            "new legal prediction automatically resumes without moving the aim");
    }
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[1]={1,0,8};
        aimed=ProjectionTarget{{23,0,0},{23,0,0},1,&stone,{23.5f,.25f,.5f}};
        planOutcomes[23]=true;
        fixtureAfterEquipment=[&]{player.view={1,0,0};};
        player.view={0,0,1};
        tickEasyPlaceImpl(player);
        check(sent.empty() && player.selected==1,"changed view cancels stale placement after equipment");
        aimed=ProjectionTarget{{24,0,0},{24,0,0},1,&stone,{24.5f,.25f,.5f}};
        planOutcomes[24]=true;
        fixtureTime+=50;
        tickEasyPlaceImpl(player);
        check(sent.size()==1 && plannedCells.back()==24,"next tick plans from fresh aim");
    }
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.inventory.items[12]={1,0,12};
        aimed=ProjectionTarget{{25,0,0},{25,0,0},1,&stone,{25.5f,.25f,.5f}};
        planOutcomes[25]=true;
        tickEasyPlaceImpl(player);
        applySwapEcho(player,swapSent.at(0));
        fixtureTime+=280;
        tickEasyPlaceImpl(player);
        check(state.swapRetryWindow()==330 && sent.size()==1 && state.nextSwapAt()==0,
            "late echo extends retry window without delaying confirmed placement");
        auto receipt=state.recordInventorySwap(makeSwapReceipt(12,0,player.inventory.items[0],{},fixtureTime));
        check(receipt.retryAt==fixtureTime+330,"next exchange uses measured window");
        state.observeSwapDelay(receipt,fixtureTime+50);
        check(state.swapRetryWindow()<330 && state.swapRetryWindow()>=200,"faster replies shrink retry window");
        state.resetDimensionSession();
        check(state.swapRetryWindow()==200,"new world drops prior delay history");
    }
    // D. An empty destination slot is preselected while the
    // exchange is in flight, but no placement may precede the authoritative
    // local after-image. The deferred MobEquipment must be announced before
    // the ItemUse on the confirmed tick.
    for(int initialSlot:{0,4}) {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.selected = initialSlot;
        player.inventory.items[4] = {9, 0, 64};
        player.inventory.items[2] = {9, 0, 64};
        player.inventory.items[12] = {1, 0, 64};  // stone only in backpack
        aimed = ProjectionTarget{{5600, 0, 0}, {5600, 0, 0}, 1, &stone,
            {5600.5f, 0.25f, 0.5f}};
        planOutcomes[5600] = true;
        tickEasyPlaceImpl(player);
        check(swapSent.size() == 1 && sent.empty(),
            "R8 empty destination: one exchange starts, no placement before its after-image");
        check(player.selected == 0 && player.getInventory().getItem(0).isNull(),
            "R8 empty destination: a spare non-selected empty slot is preselected");
        fixtureTime += 50;
        tickEasyPlaceImpl(player);
        check(sent.empty(),
            "R8 empty destination: the still-empty slot never places a ghost block");
        applySwapEcho(player, swapSent.front());
        fixtureTime += 50;
        tickEasyPlaceImpl(player);
        check(sent.size() == 1 && sent[0].slot == 0,
            "R8 empty destination: the confirmed after-image enables the placement");
        check(fixtureWireOrder == std::vector<std::pair<std::string, int>>(
                {{"equip", 0}, {"send", 0}}),
            "R8 empty destination: the deferred equipment is announced before ItemUse");
    }

    // E. A deliberate manual slot change for the same aim is honoured. The
    // aim phase must not scroll the player back or place against their choice.
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.selected = 0;
        player.inventory.items[0] = {2, 0, 64};  // dirt held
        player.inventory.items[2] = {1, 0, 64};  // stone
        player.inventory.items[6] = {9, 0, 1};   // user's manual choice
        aimed = ProjectionTarget{{5800, 0, 0}, {5800, 0, 0}, 1, &stone,
            {5800.5f, 0.25f, 0.5f}};
        planOutcomes[5800] = false; // keep the aim live without dispatch
        std::uint64_t const t0 = fixtureTime;
        tickEasyPlaceImpl(player);
        check(player.selected == 2 && sent.empty(),
            "R8 user override: the aim phase preselects the required material first");
        player.selected = 6;  // real hotbar input while still aiming at the cell
        fixtureTime = t0 + 50;
        tickEasyPlaceImpl(player);
        check(player.selected == 6 && sent.empty() && swapSent.empty(),
            "R8 user override: a deliberate manual slot change is not overridden");
        fixtureTime = t0 + 100;
        tickEasyPlaceImpl(player);
        check(player.selected == 6 && sent.empty(),
            "R8 user override: later ticks do not override the player choice");
        aimed = ProjectionTarget{{5803, 0, 0}, {5803, 0, 0}, 1, &stone,
            {5803.5f, 0.25f, 0.5f}};
        planOutcomes[5803] = true;
        fixtureTime = t0 + 150;
        tickEasyPlaceImpl(player);
        check(player.selected == 2 && sent.size() == 1 && sent[0].slot == 2,
            "R8 user override: a new aim target resumes automatic selection");
    }

    // F. A queued native rotation owns the selected stack. No early selection
    // may invalidate the pending AuthInput.
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.selected = 0;
        player.inventory.items[0] = {2, 0, 64};
        player.inventory.items[3] = {1, 0, 64};
        aimed = ProjectionTarget{{6000, 0, 0}, {6000, 0, 0}, 1, &stone,
            {6000.5f, 0.25f, 0.5f}};
        planOutcomes[6000] = true;
        detail::fixtureRotationBusy = true;
        tickEasyPlaceImpl(player);
        check(player.selected == 0 && player.setSlotCalls == 0
            && sent.empty() && swapSent.empty(),
            "R8 rotation ownership: a queued native input keeps the selected stack stable");
        detail::fixtureRotationBusy = false;
        fixtureTime += 50;
        tickEasyPlaceImpl(player);
        check(player.selected == 3 && sent.size() == 1,
            "R8 rotation ownership: selection and placement resume after delivery");
    }

    // G. GUI/input guards still gate the new phase.
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.selected = 0;
        player.inventory.items[0] = {2, 0, 64};
        player.inventory.items[3] = {1, 0, 64};
        aimed = ProjectionTarget{{6200, 0, 0}, {6200, 0, 0}, 1, &stone,
            {6200.5f, 0.25f, 0.5f}};
        planOutcomes[6200] = true;
        fixtureGui = true;
        tickEasyPlaceImpl(player);
        check(player.selected == 0 && sent.empty(),
            "R8 guards: the LHolo GUI never changes the held slot");
        fixtureGui = false;
        fixtureClient.inputEnabled = false;
        tickEasyPlaceImpl(player);
        check(player.selected == 0 && sent.empty(),
            "R8 guards: disabled game input never changes the held slot");
        fixtureClient.inputEnabled = true;
        fixtureTime += 50;
        tickEasyPlaceImpl(player);
        check(player.selected == 3 && sent.size() == 1,
            "R8 guards: gameplay input restoration selects and places normally");
    }

    // H. Revalidation before dispatch. A stack moved between the equipment
    // announcement and the use packet must not be named by the placement.
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.selected = 0;
        player.inventory.items[0] = {2, 0, 64};
        player.inventory.items[3] = {1, 0, 64};
        aimed = ProjectionTarget{{6400, 0, 0}, {6400, 0, 0}, 1, &stone,
            {6400.5f, 0.25f, 0.5f}};
        planOutcomes[6400] = true;
        fixtureAfterEquipment = [&player] {
            player.inventory.items[3] = {};
            player.inventory.items[7] = {1, 0, 64};
        };
        tickEasyPlaceImpl(player);
        check(sent.empty(),
            "R8 revalidation: a stack moved after equipment is not used by a stale placement");
        check(player.selected == 3,
            "R8 revalidation: the stale local selection is not trusted as success");
        fixtureTime += 50;
        tickEasyPlaceImpl(player);
        check(sent.size() == 1 && sent[0].slot == 7,
            "R8 revalidation: the next tick selects and uses the real new stack");
    }

    // H2. A same-slot material variant change after the equipment packet must
    // not be sent against a plan built for the old aux value.
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.selected = 0;
        player.inventory.items[0] = {2, 0, 64};
        player.inventory.items[3] = {1, 0, 64};
        aimed = ProjectionTarget{{6420, 0, 0}, {6420, 0, 0}, 1, &stone,
            {6420.5f, 0.25f, 0.5f}};
        planOutcomes[6420] = true;
        fixtureAfterEquipment = [&player] {
            player.inventory.items[3] = {1, 7, 64};
        };
        tickEasyPlaceImpl(player);
        check(sent.empty(),
            "R8 revalidation: a same-slot aux change after equipment is rejected");
        fixtureTime += 50;
        tickEasyPlaceImpl(player);
        check(sent.size() == 1 && sent[0].slot == 3 && sent[0].item.aux == 7,
            "R8 revalidation: the next tick re-plans with the changed real stack");
    }

    // J. Losing the crosshair ends the aim acquisition, so a manual override
    // cannot survive looking away and back at the same cell.
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.selected = 0;
        player.inventory.items[0] = {2, 0, 64};
        player.inventory.items[2] = {1, 0, 64};
        auto const cell = ProjectionTarget{{6800, 0, 0}, {6800, 0, 0}, 1,
            &stone, {6800.5f, 0.25f, 0.5f}};
        aimed = cell;
        planOutcomes[6800] = false;
        std::uint64_t const t0 = fixtureTime;
        tickEasyPlaceImpl(player);
        check(player.selected == 2 && sent.empty(),
            "R8 aim loss: material preselected despite an impossible plan");
        player.selected = 6;  // deliberate manual change
        fixtureTime = t0 + 50;
        tickEasyPlaceImpl(player);
        check(player.selected == 6 && sent.empty(),
            "R8 aim loss: the manual change is honoured for the same target");
        aimed.reset();
        fixtureTime = t0 + 100;
        tickEasyPlaceImpl(player);
        aimed = cell;
        planOutcomes[6800] = true;
        fixtureTime = t0 + 150;
        tickEasyPlaceImpl(player);
        check(player.selected == 2 && sent.size() == 1,
            "R8 aim loss: re-acquiring the cell resumes automatic selection");
    }

    // K. A mode change retires the aim decision (including a manual override),
    // so re-enabling Easy Place selects the aimed material again.
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Easy);
        player.selected = 0;
        player.inventory.items[0] = {2, 0, 64};
        player.inventory.items[2] = {1, 0, 64};
        aimed = ProjectionTarget{{7000, 0, 0}, {7000, 0, 0}, 1, &stone,
            {7000.5f, 0.25f, 0.5f}};
        planOutcomes[7000] = false;
        std::uint64_t const t0 = fixtureTime;
        tickEasyPlaceImpl(player);
        player.selected = 6;
        fixtureTime = t0 + 50;
        tickEasyPlaceImpl(player);
        state.setPlacementMode(PlacementMode::Off);
        fixtureTime = t0 + 100;
        tickEasyPlaceImpl(player);
        state.setPlacementMode(PlacementMode::Easy);
        fixtureTime = t0 + 150;
        tickEasyPlaceImpl(player);
        check(player.selected == 2 && sent.empty(),
            "R8 mode reset: re-enabling Easy Place reselects despite the manual override");
    }

    // I. Non-ordinary modes keep their previous selection timing: manual mode
    // still does not select before its press/repeat gate.
    {
        reset(player);
        state.setPlacementMode(PlacementMode::Manual);
        player.selected = 0;
        player.inventory.items[0] = {2, 0, 64};
        player.inventory.items[3] = {1, 0, 64};
        aimed = ProjectionTarget{{6600, 0, 0}, {6600, 0, 0}, 1, &stone,
            {6600.5f, 0.25f, 0.5f}};
        planOutcomes[6600] = true;
        tickEasyPlaceImpl(player);
        check(player.selected == 0 && player.setSlotCalls == 0 && sent.empty(),
            "R8 mode scope: manual mode selection remains gated by its press request");
    }

    std::printf("R8_AIM_CHECKS checks=%d newFailures=%d server=NOT_RUN "
                "native=NOT_RUN sampling=20Hz_game_tick\n",
        checks - before, failures);
}

} // namespace r8qa
