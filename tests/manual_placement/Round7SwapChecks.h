#pragma once
// Round 7: offline measurement of ordinary Easy Place material switching.
//
// The extracted production tick body runs unchanged. A deterministic echo
// model applies the after-images of NormalTransaction swap packets after a
// configurable delay. This is an inventory-echo model for latency bookkeeping,
// NOT BDS/server acceptance evidence: no server process, native prediction,
// ItemUse acknowledgement or item-consumption authority is exercised.
#include <algorithm>
#include <cstdio>
#include <vector>

namespace r7qa {

struct EchoServer {
    int echoDelayMs{50};
    bool deliver{true};
    std::size_t next{};
    std::size_t delivered{};
    std::size_t rejected{};
    std::size_t dropped{};

    // Apply every swap whose modelled network echo is due. Before-images are
    // validated atomically, so a stale resend whose exchange already applied is
    // rejected by the server model instead of being applied twice. An
    // undelivered swap models a rejected/lost request and is not replayed by a
    // later resend.
    void pump(Player& player) {
        while (next < swapSent.size()) {
            auto const& swap = swapSent[next];
            if (fixtureTime < swap.time + static_cast<std::uint64_t>(echoDelayMs)) break;
            if (deliver) {
                bool applicable = true;
                for (auto const& action : swap.actions) {
                    if (!(player.inventory.items.at(action.slot) == action.before)) {
                        applicable = false;
                        break;
                    }
                }
                if (applicable) {
                    for (auto const& action : swap.actions)
                        player.inventory.items.at(action.slot) = action.after;
                    ++delivered;
                } else {
                    ++rejected;
                }
            } else {
                ++dropped;
            }
            ++next;
        }
    }
};

// Server-side item-use echo: a confirmed placement consumes one item from the
// slot it was sent from. Test-only; production never edits the local stack.
struct ConsumptionModel {
    std::size_t next{};
    void pump(Player& player) {
        while (next < sent.size()) {
            auto const& shot = sent[next];
            if (fixtureTime < shot.time + 50) break;
            auto& slot = player.inventory.items.at(shot.slot);
            if (!slot.isNull() && --slot.count <= 0) slot = ItemStack{};
            ++next;
        }
    }
};

struct Metrics {
    int targets{};
    int dispatched{};
    int sent{};
    int dispatchWaitTicks{};
    int maxDispatchWaitTicks{};
    int swaps{};
    int firstTickDispatches{};
};

void printMetrics(char const* scenario, Metrics const& m) {
    std::printf(
        "R7_SWAP_METRICS {\"scenario\":\"%s\",\"targets\":%d,\"dispatched\":%d,"
        "\"dispatch_wait_ticks\":%d,\"max_wait_ticks\":%d,\"first_tick_dispatches\":%d,"
        "\"swaps\":%d,\"sent\":%d,\"server\":\"offline-echo-model\"}\n",
        scenario, m.targets, m.dispatched, m.dispatchWaitTicks,
        m.maxDispatchWaitTicks, m.firstTickDispatches, m.swaps, m.sent);
}

// Aim at one new cell per target and advance game ticks (50 ms) until the
// production tick body dispatches or the per-target bound expires.
template <class BeforeTick>
Metrics runSequence(
    Player& player, std::vector<Block const*> const& targets, EchoServer& server,
    int maxTicksPerTarget, BeforeTick&& beforeTick
) {
    Metrics metrics;
    for (std::size_t i = 0; i < targets.size(); ++i) {
        int const cellX = 300 + static_cast<int>(i) * 3;
        aimed = ProjectionTarget{{cellX, 0, 0}, {cellX, 0, 0}, 1, targets[i],
            {static_cast<float>(cellX) + 0.5f, 0.25f, 0.5f}};
        planOutcomes[cellX] = true;
        ++metrics.targets;
        std::size_t const sentBefore = sent.size();
        std::size_t const swapsBefore = swapSent.size();
        int waited = 0;
        while (sent.size() == sentBefore && waited < maxTicksPerTarget) {
            beforeTick(player);
            server.pump(player);
            tickEasyPlaceImpl(player);
            ++waited;
            if (sent.size() > sentBefore) {
                ++metrics.dispatched;
                metrics.dispatchWaitTicks += waited;
                metrics.maxDispatchWaitTicks = std::max(metrics.maxDispatchWaitTicks, waited);
                if (waited == 1) ++metrics.firstTickDispatches;
            }
            fixtureTime += 50;
        }
        metrics.sent += static_cast<int>(sent.size() - sentBefore);
        metrics.swaps += static_cast<int>(swapSent.size() - swapsBefore);
    }
    return metrics;
}

// Full hotbar: stone is held in slot 0 and eight unrelated stacks occupy 1..8.
void fullHotbar(Player& player, std::uint64_t selectedStoneCount = 64) {
    reset(player);
    placementState().setEnabled(true);
    player.selected = 0;
    player.inventory.items[0] = {1, 0, static_cast<int>(selectedStoneCount)};
    for (int slot = 1; slot < 9; ++slot)
        player.inventory.items[slot] = {50 + slot, 0, 64};
}

void emptyHotbar(Player& player) {
    reset(player);
    placementState().setEnabled(true);
    player.selected = 0;
}

void runRound7SwapChecks(Player& player) {
    int const before = checks;
    // Defaults for the local scenario blocks.
    Block stone;
    Block dirt;
    dirt.name = "minecraft:dirt";
    dirt.material = 2;
    dirt.mNetworkId = 22;
    Block gravel;
    gravel.name = "minecraft:gravel";
    gravel.material = 3;
    gravel.mNetworkId = 23;

    // A. Alternating hotbar/backpack material with a full bar. The old target
    // choice swapped every material through the selected slot; the held stack
    // is the material just placed, so the two alternated through one slot.
    {
        fullHotbar(player);
        player.inventory.items[12] = {2, 0, 64};
        std::vector<Block const*> const targets{
            &stone, &dirt, &stone, &dirt, &stone, &dirt, &stone, &dirt};
        EchoServer server{};
        auto const metrics = runSequence(player, targets, server, 8,
            [](Player&) {});
        printMetrics("alternating-full-hotbar", metrics);
        check(metrics.dispatched == 8,
            "R7 alternating full hotbar dispatches every target");
        check(metrics.swaps == 1,
            "R7 full hotbar keeps the placed stack and swaps the new material in once");
        check(metrics.dispatchWaitTicks <= 9,
            "R7 alternating full hotbar reaches a one-tick steady state");
    }

    // B. Two backpack-only materials alternating with a full bar.
    {
        fullHotbar(player);
        player.inventory.items[12] = {2, 0, 64};
        player.inventory.items[13] = {3, 0, 64};
        std::vector<Block const*> const targets{
            &dirt, &gravel, &dirt, &gravel, &dirt, &gravel, &dirt, &gravel};
        EchoServer server{};
        auto const metrics = runSequence(player, targets, server, 8,
            [](Player&) {});
        printMetrics("two-backpack-materials-full-hotbar", metrics);
        check(metrics.dispatched == 8,
            "R7 two backpack materials dispatch every target");
        check(metrics.swaps == 2,
            "R7 two backpack materials occupy two hotbar slots instead of thrashing");
    }

    // C. Empty hotbar: the existing empty-slot preference must keep its
    // one-swap-per-new-material behaviour.
    {
        emptyHotbar(player);
        player.inventory.items[12] = {2, 0, 64};
        player.inventory.items[13] = {3, 0, 64};
        std::vector<Block const*> const targets{
            &dirt, &gravel, &dirt, &gravel, &dirt, &gravel};
        EchoServer server{};
        auto const metrics = runSequence(player, targets, server, 8,
            [](Player&) {});
        printMetrics("empty-hotbar", metrics);
        check(metrics.dispatched == 6,
            "R7 empty hotbar dispatches every target");
        check(metrics.swaps == 2,
            "R7 empty hotbar keeps one swap per newly introduced material");
    }

    // D. Slow server echo (300 ms, beyond the 200 ms retry floor). The queued
    // exchange cannot be placed before its after-image; exactly one bounded
    // resend is allowed while the first echo is still in flight.
    {
        fullHotbar(player);
        player.inventory.items[12] = {2, 0, 64};
        std::vector<Block const*> const targets{&dirt, &dirt, &dirt, &dirt};
        EchoServer server{300, true};
        auto const metrics = runSequence(player, targets, server, 12,
            [](Player&) {});
        // Settle the modelled network after the last target so the stale resend
        // is actually delivered/rejected by the before-image check.
        fixtureTime += 50;
        server.pump(player);
        printMetrics("slow-echo-300ms", metrics);
        check(metrics.dispatched == 4,
            "R7 slow echo still dispatches after the authoritative after-image");
        check(metrics.swaps == 2,
            "R7 slow echo resends at most once per 200 ms retry floor");
        check(metrics.maxDispatchWaitTicks >= 6,
            "R7 no placement is claimed before the slow echo arrives");
        check(server.delivered == 1 && server.rejected >= 1,
            "R7 stale slow-echo resend is rejected by the before-image model");
    }

    // E. Rejected swap, then a working server. No placement may be sent while
    // the exchange is unconfirmed; the bounded resend recovers.
    {
        fullHotbar(player);
        player.inventory.items[12] = {2, 0, 64};
        EchoServer server{50, false};
        std::vector<Block const*> const targets{&dirt};
        auto const rejected = runSequence(player, targets, server, 4,
            [](Player&) {});
        printMetrics("rejected-swap-before-retry", rejected);
        check(rejected.dispatched == 0 && sent.empty(),
            "R7 unconfirmed swap never dispatches a placement");
        check(rejected.swaps == 1,
            "R7 rejected swap is not replayed inside the retry floor");

        server.deliver = true;
        int const cellX = 900;
        aimed = ProjectionTarget{{cellX, 0, 0}, {cellX, 0, 0}, 1, &dirt,
            {static_cast<float>(cellX) + 0.5f, 0.25f, 0.5f}};
        planOutcomes[cellX] = true;
        int waited = 0;
        std::size_t const swapsBefore = swapSent.size();
        while (sent.empty() && waited < 8) {
            server.pump(player);
            tickEasyPlaceImpl(player);
            ++waited;
            fixtureTime += 50;
        }
        Metrics recovered;
        recovered.targets = 1;
        recovered.dispatched = sent.empty() ? 0 : 1;
        recovered.sent = recovered.dispatched;
        recovered.dispatchWaitTicks = waited;
        recovered.maxDispatchWaitTicks = waited;
        recovered.swaps = static_cast<int>(swapSent.size() - swapsBefore);
        printMetrics("rejected-swap-recovered", recovered);
        check(!sent.empty(),
            "R7 a working server after rejection recovers on the resend");
        check(waited <= 3,
            "R7 recovery places promptly after the resent exchange is visible");
    }

    // F. Depleted hotbar stack. The local stack runs out after two confirmed
    // uses; the next placement takes the backpack stack through an empty
    // selected slot and is still dispatched exactly once.
    {
        emptyHotbar(player);
        player.inventory.items[0] = {1, 0, 2};
        player.inventory.items[12] = {1, 0, 64};
        ConsumptionModel consumption;
        std::vector<Block const*> const targets{
            &stone, &stone, &stone, &stone, &stone, &stone};
        EchoServer server{};
        auto const metrics = runSequence(player, targets, server, 8,
            [&](Player& p) { consumption.pump(p); });
        printMetrics("depleted-hotbar-stack", metrics);
        check(metrics.dispatched == 6,
            "R7 a depleted hotbar stack is replenished from the backpack");
        check(metrics.swaps == 1,
            "R7 depletion needs exactly one backpack swap");
        // Drain the final confirmed use so the supplied-consumption boundary is
        // explicit rather than implied by the loop exit.
        fixtureTime += 50;
        consumption.pump(player);
        check(consumption.next == 6,
            "R7 consumption model is supplied, not a real server acknowledgement");
    }

    // G. The server applied the exchange, but the player moved the evicted
    // stack out of the backpack source slot. The hotbar after-image is already
    // authoritative and must not wait for the 200 ms retry floor.
    {
        fullHotbar(player);
        player.inventory.items[12] = {2, 0, 64};
        std::vector<Block const*> const targets{&dirt};
        EchoServer server{50, true};

        // First tick: start the exchange.
        int const cellX = 1200;
        aimed = ProjectionTarget{{cellX, 0, 0}, {cellX, 0, 0}, 1, &dirt,
            {static_cast<float>(cellX) + 0.5f, 0.25f, 0.5f}};
        planOutcomes[cellX] = true;
        tickEasyPlaceImpl(player);
        fixtureTime += 50;
        bool const started = swapSent.size() == 1 && sent.empty();
        check(started,
            "R7 receipt scenario starts with one unconfirmed exchange");
        if (started) {
            // Apply the exchange locally, then move the evicted stack somewhere
            // else so the source slot no longer carries the outgoing identity.
            for (auto const& action : swapSent.back().actions)
                player.inventory.items.at(action.slot) = action.after;
            player.inventory.items[12] = {};
            player.inventory.items[20] = {50 + 0, 0, 64};
            server.next = swapSent.size(); // echo already applied by this model

            int waited = 0;
            while (sent.empty() && waited < 8) {
                tickEasyPlaceImpl(player);
                ++waited;
                fixtureTime += 50;
            }
            Metrics metrics;
            metrics.targets = 1;
            metrics.dispatched = sent.empty() ? 0 : 1;
            metrics.sent = metrics.dispatched;
            metrics.dispatchWaitTicks = waited + 1;
            metrics.maxDispatchWaitTicks = waited + 1;
            metrics.swaps = 1;
            metrics.firstTickDispatches = 0;
            printMetrics("moved-eviction-receipt", metrics);
            check(!sent.empty(),
                "R7 a visible hotbar after-image confirms the exchange");
            check(waited <= 1,
                "R7 no unnecessary retry wait once the target slot shows the material");
        }
    }

    // H. Safe target choice: a duplicated hotbar material is the preferred
    // eviction because it removes no distinct kind from the bar.
    {
        fullHotbar(player);
        player.inventory.items[1] = {7, 0, 64};
        player.inventory.items[2] = {7, 0, 64};
        player.inventory.items[12] = {2, 0, 64};
        int const cellX = 1500;
        aimed = ProjectionTarget{{cellX, 0, 0}, {cellX, 0, 0}, 1, &dirt,
            {static_cast<float>(cellX) + 0.5f, 0.25f, 0.5f}};
        planOutcomes[cellX] = true;
        tickEasyPlaceImpl(player);
        check(swapSent.size() == 1 && swapSent.front().actions.size() == 2,
            "R7 full-bar eviction still uses one server-synchronized exchange");
        if (swapSent.size() == 1 && swapSent.front().actions.size() == 2) {
            int const target = static_cast<int>(swapSent.front().actions.back().slot);
            check(target == 1 || target == 2,
                "R7 duplicated hotbar material is the preferred eviction target");
            check(target != 0,
                "R7 currently held stack is not evicted while alternatives exist");
        }
    }

    // H2. A unique tool/weapon must never be pushed into the backpack while a
    // building stack can be evicted instead. If every other slot is a unique
    // tool, keep the old behaviour and reuse the held building slot.
    {
        fullHotbar(player);
        player.inventory.items[1] = {60, 0, 1};
        player.inventory.items[1].nonBuildingItem = true;
        player.inventory.items[2] = {61, 0, 1};
        player.inventory.items[2].nonBuildingItem = true;
        player.inventory.items[12] = {2, 0, 64};
        int const cellX = 1530;
        aimed = ProjectionTarget{{cellX, 0, 0}, {cellX, 0, 0}, 1, &dirt,
            {static_cast<float>(cellX) + 0.5f, 0.25f, 0.5f}};
        planOutcomes[cellX] = true;
        tickEasyPlaceImpl(player);
        check(swapSent.size() == 1 && swapSent.front().actions.size() == 2,
            "R7 tool-preserving eviction still uses one synchronized exchange");
        if (swapSent.size() == 1 && swapSent.front().actions.size() == 2) {
            int const target = static_cast<int>(swapSent.front().actions.back().slot);
            check(target >= 3 && target <= 8,
                "R7 unique tool and weapon slots are not chosen for eviction");
        }

        fullHotbar(player);
        for (int slot = 1; slot < 9; ++slot) {
            player.inventory.items[slot] = {60 + slot, 0, 1};
            player.inventory.items[slot].nonBuildingItem = true;
        }
        player.inventory.items[12] = {2, 0, 64};
        int const cellY = 1533;
        aimed = ProjectionTarget{{cellY, 0, 0}, {cellY, 0, 0}, 1, &dirt,
            {static_cast<float>(cellY) + 0.5f, 0.25f, 0.5f}};
        planOutcomes[cellY] = true;
        tickEasyPlaceImpl(player);
        check(swapSent.size() == 1
                && swapSent.front().actions.back().slot == 0,
            "R7 an all-tools hotbar reuses the held building slot, never a tool");
    }

    // I. Receipt evidence. Ordinary Easy may accept the target after-image
    // alone; the other placement modes keep the strict two-slot proof.
    {
        fullHotbar(player);
        auto& state = placementState();
        state.recordInventorySwap(
            {12, 1, 2, 64, 51, 64, fixtureTime, fixtureTime + 200});
        player.inventory.items[1] = {2, 0, 64};   // target shows incoming
        player.inventory.items[12] = {99, 0, 5};  // source moved elsewhere
        check(canSendAnotherInventorySwap(player, fixtureTime + 50, true),
            "R7 ordinary Easy accepts a visible target after-image alone");
        // The accepting call consumed the receipt; re-arm it before proving the
        // stricter modes still refuse the same evidence.
        state.recordInventorySwap(
            {12, 1, 2, 64, 51, 64, fixtureTime, fixtureTime + 200});
        check(!canSendAnotherInventorySwap(player, fixtureTime + 50, false),
            "R7 other placement modes keep the strict two-slot proof");

        state.recordInventorySwap(
            {12, 1, 2, 64, 51, 64, fixtureTime, fixtureTime + 200});
        player.inventory.items[1] = {51, 0, 64};  // still the outgoing stack
        player.inventory.items[12] = {2, 0, 64};  // request not applied
        check(!canSendAnotherInventorySwap(player, fixtureTime + 50, true),
            "R7 unchanged target/source still blocks a duplicate swap");

        state.recordInventorySwap(
            {12, 1, 2, 64, 51, 64, fixtureTime, fixtureTime + 200});
        player.inventory.items[1] = {};            // incoming stack consumed
        player.inventory.items[12] = {51, 0, 64};  // outgoing arrived
        check(canSendAnotherInventorySwap(player, fixtureTime + 50, true),
            "R7 consumed target with the outgoing source still confirms the exchange");
        reset(player);
    }

    // J. Receipt latency: a confirmed exchange whose source slot was moved must
    // not delay the NEXT material exchange by the full 200 ms retry floor.
    {
        fullHotbar(player);
        player.inventory.items[12] = {2, 0, 64};  // dirt
        player.inventory.items[13] = {3, 0, 64};  // gravel
        int const dirtCell = 1600;
        aimed = ProjectionTarget{{dirtCell, 0, 0}, {dirtCell, 0, 0}, 1, &dirt,
            {static_cast<float>(dirtCell) + 0.5f, 0.25f, 0.5f}};
        planOutcomes[dirtCell] = true;
        tickEasyPlaceImpl(player);
        bool const started = swapSent.size() == 1 && sent.empty();
        check(started, "R7 next-material receipt scenario starts one exchange");
        if (started) {
            for (auto const& action : swapSent.back().actions)
                player.inventory.items.at(action.slot) = action.after;
            player.inventory.items[12] = {};  // player moved the evicted stack
            int const gravelCell = 1603;
            aimed = ProjectionTarget{{gravelCell, 0, 0}, {gravelCell, 0, 0}, 1,
                &gravel, {static_cast<float>(gravelCell) + 0.5f, 0.25f, 0.5f}};
            planOutcomes[gravelCell] = true;
            fixtureTime += 50;
            std::size_t const swapsBefore = swapSent.size();
            tickEasyPlaceImpl(player);
            check(swapSent.size() == swapsBefore + 1,
                "R7 ordinary Easy starts the next exchange without a retry wait");
        }
    }

    std::printf("R7_SWAP_CHECKS checks=%d newFailures=%d server=NOT_RUN\n",
        checks - before, failures);
}

} // namespace r7qa
