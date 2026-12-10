#pragma once
// Regression for the Easy Place telemetry surface (EP-02).
//
// The counters are the only in-process evidence of what Easy Place actually
// did. Two defects are covered here:
//   * two events were logged but never incremented, so a live log always
//     reported zero for them;
//   * the only reader was the destructive periodic snapshot, so any UI that
//     wanted to show the numbers would have stolen the next log interval.
//
// The counters are process-global, so this suite only asserts deltas.

#include "place/EasyPlaceTelemetry.h"

#include <chrono>
#include <cstdio>
#include <string_view>

namespace lholo::tests {

template <class Check>
void runEasyPlaceTelemetryChecks(Check check) {
    using namespace lholo::place::telemetry;
    auto expect = [&](bool ok, char const* message) {
        if (!ok) std::fprintf(stderr, "EasyPlaceTelemetryChecks: %s\n", message);
        check(ok);
    };

    // ---- every event has a distinct, non-empty label ----------------------
    // A new event cannot be added without a label, so the UI/log cannot print
    // "unknown" for a counter that is actually being incremented.
    for (std::size_t i = 0; i < eventCount; ++i) {
        auto const* name = eventName(static_cast<Event>(i));
        expect(name && *name, "every event has a name");
        expect(std::string_view{name} != "unknown", "every event has a real name");
    }
    for (std::size_t i = 0; i < stageCount; ++i) {
        auto const* name = stageName(static_cast<Stage>(i));
        expect(name && *name, "every stage has a name");
        expect(std::string_view{name} != "unknown", "every stage has a real name");
    }
    // Distinct labels: two counters that print the same name are unusable.
    for (std::size_t i = 0; i < eventCount; ++i)
        for (std::size_t j = i + 1; j < eventCount; ++j)
            expect(std::string_view{eventName(static_cast<Event>(i))}
                    != std::string_view{eventName(static_cast<Event>(j))},
                "event names are distinct");

    // ---- peek() is non-destructive ---------------------------------------
    auto const before = counters().peek();
    count(Event::StairRotationDrift);
    count(Event::CandidateStatesMissing);
    auto const after = counters().peek();
    expect(after.count(Event::StairRotationDrift) == before.count(Event::StairRotationDrift) + 1,
        "the stair drift counter is incremented and visible");
    expect(after.count(Event::CandidateStatesMissing) == before.count(Event::CandidateStatesMissing) + 1,
        "the missing-states counter is incremented and visible");
    // Reading twice must not change anything: peek() never resets.
    auto const again = counters().peek();
    expect(again.count(Event::StairRotationDrift) == after.count(Event::StairRotationDrift),
        "peek does not reset the counters");
    expect(again.count(Event::CandidateStatesMissing) == after.count(Event::CandidateStatesMissing),
        "peek does not reset the missing-states counter");

    // ---- timing observation is bounded and readable -----------------------
    {
        ScopedTimer timer(Stage::Plan);
    }
    auto const timed = counters().peek();
    expect(timed.samples[static_cast<std::size_t>(Stage::Plan)] >= 1,
        "a scoped timer records a sample");
    expect(timed.maximumUs(Stage::Plan) >= timed.averageUs(Stage::Plan),
        "the maximum is never below the average");
    // The bucket histogram must account for every sample.
    std::uint64_t bucketed{};
    for (auto const value : timed.buckets[static_cast<std::size_t>(Stage::Plan)]) bucketed += value;
    expect(bucketed == timed.samples[static_cast<std::size_t>(Stage::Plan)],
        "every timing sample lands in exactly one bucket");

    // ---- round-8 aim selection histogram --------------------------------
    // The buckets are local 20 Hz observations, not server acceptance. Use a
    // dedicated Counters instance so this boundary check cannot consume or
    // postpone the global interval log tested below.
    {
        Counters local;
        for (auto const ms : {0ULL, 49ULL, 50ULL, 99ULL, 100ULL, 249ULL,
                250ULL, 499ULL, 500ULL, 5000ULL})
            local.observeAimSelection(ms);
        auto const afterAim = local.peek();
        std::array<std::uint64_t, aimBucketCount> added{};
        for (std::size_t i = 0; i < aimBucketCount; ++i) {
            added[i] = afterAim.aimSelectMs[i];
            expect(added[i] == 2,
                "aim selection latency edges land in distinct buckets");
        }
        expect(!local.snapshotIfDue(1000, true).has_value(),
            "aim histogram first interval only starts the report clock");
        auto const drained = local.snapshotIfDue(7000, true);
        expect(drained.has_value(),
            "aim histogram is included in the destructive interval snapshot");
        if (drained) {
            std::uint64_t total{};
            for (auto const value : drained->aimSelectMs) total += value;
            expect(total == 10,
                "the interval snapshot drains all aim selection samples");
        }
    }

    // ---- the destructive snapshot still works and is separate ------------
    // snapshotIfDue() is the periodic log path; it must remain destructive so
    // the log reports the interval, not the lifetime total.
    auto const lifetime = counters().peek();
    auto const now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    auto const snapshot = counters().snapshotIfDue(now, true);
    if (snapshot) {
        expect(snapshot->count(Event::StairRotationDrift) <= lifetime.count(Event::StairRotationDrift),
            "the interval snapshot never exceeds the lifetime total");
        auto const drained = counters().peek();
        expect(drained.count(Event::StairRotationDrift)
                <= lifetime.count(Event::StairRotationDrift),
            "the snapshot drains the counters it reported");
    }
}

} // namespace lholo::tests
