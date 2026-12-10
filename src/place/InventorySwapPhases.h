#pragma once
// Bounded value-only request traces. No player/world/item text or network IDs
// are logged. Times are local observations, NOT acknowledgements or RTT.
#include <array>
#include <cstdint>
#include <mutex>
namespace lholo::place::telemetry {
enum class SwapPhase : unsigned {
    Notification, AfterImage, Ready, Selection, Dispatch, Send,
    Queued, NativeAttempt, NativeTrue, NativeFalse, LocalApplied, Rejected, Count
};
enum class SwapReason : unsigned {
    SourceIdentity, SourceCount, TargetIdentity, TargetCount, TargetNetId,
    AimMoved, AimRetargeted, Owner, Busy, Interval, TickBudget, Partial, MissingIdentity, Count
};
struct SwapPhaseRow {
    std::uint64_t serial{}, issue{};
    int source{}, target{};
    std::array<std::uint64_t, static_cast<unsigned>(SwapPhase::Count)> at{};
    std::uint32_t reasons{};
    bool dirty{};
};
class SwapPhases {
    std::mutex mutex;
    std::array<SwapPhaseRow, 8> rows{};
public:
    void begin(std::uint64_t serial, std::uint64_t now, int source, int target) {
        if (!serial) return;
        std::lock_guard lock(mutex);
        rows[serial % rows.size()] = {serial, now, source, target, {}, 0, true};
    }
    void mark(std::uint64_t serial, SwapPhase phase, std::uint64_t now) {
        if (!serial) return;
        std::lock_guard lock(mutex);
        auto& row = rows[serial % rows.size()];
        if (row.serial != serial || now < row.issue) return;
        auto& at = row.at[static_cast<unsigned>(phase)];
        if (!at) { at = now; row.dirty = true; }
    }
    void reason(std::uint64_t serial, SwapReason reason) {
        if (!serial) return;
        std::lock_guard lock(mutex);
        auto& row = rows[serial % rows.size()];
        if (row.serial != serial) return;
        auto const bit = std::uint32_t{1} << static_cast<unsigned>(reason);
        if (!(row.reasons & bit)) { row.reasons |= bit; row.dirty = true; }
    }
    std::array<SwapPhaseRow, 8> drain() {
        std::lock_guard lock(mutex);
        auto result = rows;
        for (auto& row : rows) row.dirty = false;
        return result;
    }
};
inline SwapPhases& swapPhases() { static SwapPhases value; return value; }
// Independent local observations. None of these constitutes server acceptance.
inline void recordNativeSwapResult(std::uint64_t serial, bool returned,
    bool localApplied, bool sendObserved, std::uint64_t now) {
    auto& phases = swapPhases();
    phases.mark(serial, returned ? SwapPhase::NativeTrue : SwapPhase::NativeFalse, now);
    if (localApplied) phases.mark(serial, SwapPhase::LocalApplied, now);
    if (sendObserved) phases.mark(serial, SwapPhase::Send, now);
}
} // namespace lholo::place::telemetry
