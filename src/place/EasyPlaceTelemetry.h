#pragma once
// R16: bounded in-process Easy Place counters. No hooks, heap allocations,
// disk writes or logging in the placement hot path.
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace lholo::place::telemetry {

enum class Event : std::size_t {
    Tick, Auto, Range, Manual, NoTarget, NoMaterial, PlanRejected,
    FailedPlanCached, RecentCellLock, GlobalInterval, ManualRepeatGate,
    SwapRequested, PacketSent, NativeQueued, DispatchRejected, Suppressed,
    ConnectivityAccepted, ConnectivityRejected,
    StairQueued, StairPlanRejected, StairRotationDrift,
    InventorySwapBlocked, InventorySwapResolved,
    NativeAttempt, NativeReturnedTrue, NativeReturnedFalse, NativeNoGameMode,
    NativeLocalConfirm, NativeSendObserved, NativeRejected,
    OrientationNoCandidate, OrientationMissingPredictor,
    BurstSecond, BurstThird, BurstFourth,
    PlanAccepted, CandidateLegacy, CandidateNoSupport,
    CandidateNonOpaque, CandidateStatesMissing,
    CountBudgetZero, AuxChanged, SelectedSlotChanged,
    EquipmentSent, EquipmentFailed, SelectedSlotMismatch,
    LegacySlotDeferred, BeforeDispatch,
    // Round 8: ordinary-Easy aim pre-selection. These are local selected-slot
    // observations, never server acceptance or placement evidence.
    AimPreselect, AimPreselectSwap, AimUserOverride, AimEquipmentSynced,
    AimStackStale,
    // Event-driven ordinary-Easy continuation after an applied inventory
    // after-image. Latency is issuedAt -> safe dispatch opportunity, not server
    // acknowledgement.
    InventoryResumeAttempted, InventoryResumeReady,
    InventoryResumeCanceled, InventoryResumeFallback,
    InventoryResumeSynchronous,
    PlacementTickBudget,
    // Reasons count observations, not unique exchanges. Duplicate notifications
    // and later safe-tick validation can contribute to the same request.
    ResumeForeignThread, ResumeReentrant, ResumeDuplicate, ResumePartialImage,
    ResumeExpired, ResumeOwnerChanged, ResumeSerialMismatch, ResumeStaleAim,
    ResumeResourceUnavailable, ResumeLifecycleStopped, ResumeRuntimeUnavailable,
    ResumeDispatchSent, ResumeDispatchQueued, ResumeDispatchRejected,
    ResumeNativeSendObserved,
    Count
};

enum class Stage : std::size_t { Tick, Ray, Plan, Count };

constexpr std::size_t eventCount=static_cast<std::size_t>(Event::Count);
constexpr std::size_t stageCount=static_cast<std::size_t>(Stage::Count);
constexpr std::size_t bucketCount=6;
// Round 8: sampled aim-observation -> local selected-slot change latency.
// The bucket edges are milliseconds; the last bucket is open-ended.
constexpr std::size_t aimBucketCount=5;
// Resume issue -> first safe dispatch opportunity. 0-9, 10-24, 25-49, 50-99,
// >=100 ms. This measures local scheduling only, never network/server time.
constexpr std::size_t resumeBucketCount=5;

struct Snapshot {
    std::array<std::uint64_t,eventCount> event{};
    std::array<std::uint64_t,stageCount> samples{};
    std::array<std::uint64_t,stageCount> totalUs{};
    std::array<std::uint64_t,stageCount> maxUs{};
    std::array<std::array<std::uint64_t,bucketCount>,stageCount> buckets{};
    std::array<std::uint64_t,aimBucketCount> aimSelectMs{};
    std::array<std::uint64_t,resumeBucketCount> resumeMs{};
    [[nodiscard]] std::uint64_t count(Event e) const noexcept {
        return event[static_cast<std::size_t>(e)];
    }
    [[nodiscard]] std::uint64_t averageUs(Stage stage) const noexcept {
        auto const n=static_cast<std::size_t>(stage);
        return samples[n]?totalUs[n]/samples[n]:0;
    }
    [[nodiscard]] std::uint64_t maximumUs(Stage stage) const noexcept {
        return maxUs[static_cast<std::size_t>(stage)];
    }
    [[nodiscard]] std::uint64_t above4ms(Stage stage) const noexcept {
        auto const& v=buckets[static_cast<std::size_t>(stage)];
        return v[4]+v[5];
    }
};

class Counters {
    std::array<std::atomic<std::uint64_t>,eventCount> mEvents{};
    std::array<std::atomic<std::uint64_t>,stageCount> mSamples{};
    std::array<std::atomic<std::uint64_t>,stageCount> mTotals{};
    std::array<std::atomic<std::uint64_t>,stageCount> mMax{};
    std::array<std::array<std::atomic<std::uint64_t>,bucketCount>,stageCount> mBuckets{};
    std::array<std::atomic<std::uint64_t>,aimBucketCount> mAimSelectMs{};
    std::array<std::atomic<std::uint64_t>,resumeBucketCount> mResumeMs{};
    std::atomic<std::uint64_t> mNextReportAt{0};
    std::atomic<std::uint64_t> mNextPlanFailureLogAt{0};

public:
    // Detailed planner failures share a bounded log allowance even when camera
    // movement invalidates the negative cache. Aggregate counters retain every
    // failure; this changes diagnostics only, never planning or retry eligibility.
    [[nodiscard]] bool allowPlanFailureLog(std::uint64_t now) noexcept {
        auto expected = mNextPlanFailureLogAt.load(std::memory_order_relaxed);
        return now >= expected && mNextPlanFailureLogAt.compare_exchange_strong(
            expected, now + 500, std::memory_order_relaxed, std::memory_order_relaxed);
    }
    void count(Event event) noexcept {
        mEvents[static_cast<std::size_t>(event)].fetch_add(1,std::memory_order_relaxed);
    }
    // Local aim-observation -> selection latency, measured at the 20 Hz tick.
    // It excludes the time before the first observation and any server action.
    void observeAimSelection(std::uint64_t ms) noexcept {
        std::size_t bucket=0;
        while(bucket<aimBucketCount-1 && ms>=kAimThresholds[bucket]) ++bucket;
        mAimSelectMs[bucket].fetch_add(1,std::memory_order_relaxed);
    }
    // Local issue -> continuation opportunity latency. Never server ack time.
    void observeInventoryResume(std::uint64_t ms) noexcept {
        std::size_t bucket=0;
        while(bucket<resumeBucketCount-1 && ms>=kResumeThresholds[bucket]) ++bucket;
        mResumeMs[bucket].fetch_add(1,std::memory_order_relaxed);
    }
    void observe(Stage stage,std::uint64_t us) noexcept {
        auto const s=static_cast<std::size_t>(stage);
        mSamples[s].fetch_add(1,std::memory_order_relaxed);
        mTotals[s].fetch_add(us,std::memory_order_relaxed);
        auto max=mMax[s].load(std::memory_order_relaxed);
        while(max<us && !mMax[s].compare_exchange_weak(
              max,us,std::memory_order_relaxed,std::memory_order_relaxed)) {}
        std::size_t bucket=0;
        while(bucket<bucketCount-1 && us>=kThresholds[bucket]) ++bucket;
        mBuckets[s][bucket].fetch_add(1,std::memory_order_relaxed);
    }
    [[nodiscard]] std::optional<Snapshot> snapshotIfDue(
        std::uint64_t now,bool active
    ) noexcept {
        if(!active) return std::nullopt;
        auto expected=mNextReportAt.load(std::memory_order_relaxed);
        if(expected==0) {
            auto const next=now+5'000;
            (void)mNextReportAt.compare_exchange_strong(
                expected,next,std::memory_order_relaxed,std::memory_order_relaxed);
            return std::nullopt;
        }
        if(now<expected || !mNextReportAt.compare_exchange_strong(
                expected,now+5'000,std::memory_order_relaxed,std::memory_order_relaxed))
            return std::nullopt;
        Snapshot result;
        for(std::size_t i=0;i<eventCount;++i)
            result.event[i]=mEvents[i].exchange(0,std::memory_order_relaxed);
        for(std::size_t i=0;i<stageCount;++i) {
            result.samples[i]=mSamples[i].exchange(0,std::memory_order_relaxed);
            result.totalUs[i]=mTotals[i].exchange(0,std::memory_order_relaxed);
            result.maxUs[i]=mMax[i].exchange(0,std::memory_order_relaxed);
            for(std::size_t b=0;b<bucketCount;++b)
                result.buckets[i][b]=mBuckets[i][b].exchange(0,std::memory_order_relaxed);
        }
        for(std::size_t i=0;i<aimBucketCount;++i)
            result.aimSelectMs[i]=mAimSelectMs[i].exchange(0,std::memory_order_relaxed);
        for(std::size_t i=0;i<resumeBucketCount;++i)
            result.resumeMs[i]=mResumeMs[i].exchange(0,std::memory_order_relaxed);
        return result;
    }
    // Non-destructive read for the settings page. Unlike snapshotIfDue() this
    // does NOT reset the counters, so showing the numbers cannot hide the next
    // periodic log line or steal its interval.
    [[nodiscard]] Snapshot peek() const noexcept {
        Snapshot result;
        for(std::size_t i=0;i<eventCount;++i)
            result.event[i]=mEvents[i].load(std::memory_order_relaxed);
        for(std::size_t i=0;i<stageCount;++i) {
            result.samples[i]=mSamples[i].load(std::memory_order_relaxed);
            result.totalUs[i]=mTotals[i].load(std::memory_order_relaxed);
            result.maxUs[i]=mMax[i].load(std::memory_order_relaxed);
            for(std::size_t b=0;b<bucketCount;++b)
                result.buckets[i][b]=mBuckets[i][b].load(std::memory_order_relaxed);
        }
        for(std::size_t i=0;i<aimBucketCount;++i)
            result.aimSelectMs[i]=mAimSelectMs[i].load(std::memory_order_relaxed);
        for(std::size_t i=0;i<resumeBucketCount;++i)
            result.resumeMs[i]=mResumeMs[i].load(std::memory_order_relaxed);
        return result;
    }
private:
    static constexpr std::array<std::uint64_t,bucketCount-1> kThresholds =
        {500,1000,2000,4000,8000};
    static constexpr std::array<std::uint64_t,aimBucketCount-1> kAimThresholds =
        {50,100,250,500};
    static constexpr std::array<std::uint64_t,resumeBucketCount-1> kResumeThresholds =
        {10,25,50,100};
};

inline Counters& counters() noexcept {
    static Counters singleton;
    return singleton;
}

inline void count(Event event) noexcept { counters().count(event); }
inline void observeInventoryResume(std::uint64_t ms) noexcept {
    counters().observeInventoryResume(ms);
}

// Human-readable name for the settings page. Kept next to the enum so a new
// event cannot be added without a label.
[[nodiscard]] constexpr char const* eventName(Event event) noexcept {
    switch (event) {
    case Event::Tick: return "tick";
    case Event::Auto: return "auto";
    case Event::Range: return "range";
    case Event::Manual: return "manual";
    case Event::NoTarget: return "no-target";
    case Event::NoMaterial: return "no-material";
    case Event::PlanRejected: return "plan-rejected";
    case Event::FailedPlanCached: return "failed-plan-cached";
    case Event::RecentCellLock: return "recent-cell-lock";
    case Event::GlobalInterval: return "global-interval";
    case Event::ManualRepeatGate: return "manual-repeat-gate";
    case Event::SwapRequested: return "swap-requested";
    case Event::PacketSent: return "packet-sent";
    case Event::NativeQueued: return "native-queued";
    case Event::DispatchRejected: return "dispatch-rejected";
    case Event::Suppressed: return "suppressed";
    case Event::ConnectivityAccepted: return "connectivity-accepted";
    case Event::ConnectivityRejected: return "connectivity-rejected";
    case Event::StairQueued: return "stair-queued";
    case Event::StairPlanRejected: return "stair-plan-rejected";
    case Event::StairRotationDrift: return "stair-rotation-drift";
    case Event::InventorySwapBlocked: return "swap-blocked";
    case Event::InventorySwapResolved: return "swap-resolved";
    case Event::NativeAttempt: return "native-attempt";
    case Event::NativeReturnedTrue: return "native-true";
    case Event::NativeReturnedFalse: return "native-false";
    case Event::NativeNoGameMode: return "native-no-gamemode";
    case Event::NativeLocalConfirm: return "native-local-confirm";
    case Event::NativeSendObserved: return "native-send-observed";
    case Event::NativeRejected: return "native-rejected";
    case Event::OrientationNoCandidate: return "orientation-no-candidate";
    case Event::OrientationMissingPredictor: return "orientation-missing-predictor";
    case Event::BurstSecond: return "burst-2";
    case Event::BurstThird: return "burst-3";
    case Event::BurstFourth: return "burst-4";
    case Event::PlanAccepted: return "plan-accepted";
    case Event::CandidateLegacy: return "candidate-legacy";
    case Event::CandidateNoSupport: return "candidate-no-support";
    case Event::CandidateNonOpaque: return "candidate-non-opaque";
    case Event::CandidateStatesMissing: return "candidate-states-missing";
    case Event::CountBudgetZero: return "count-budget-zero";
    case Event::AuxChanged: return "aux-changed";
    case Event::SelectedSlotChanged: return "selected-slot-changed";
    case Event::EquipmentSent: return "equipment-sent";
    case Event::EquipmentFailed: return "equipment-failed";
    case Event::SelectedSlotMismatch: return "selected-slot-mismatch";
    case Event::LegacySlotDeferred: return "legacy-slot-deferred";
    case Event::BeforeDispatch: return "before-dispatch";
    case Event::AimPreselect: return "aim-preselect";
    case Event::AimPreselectSwap: return "aim-preselect-swap";
    case Event::AimUserOverride: return "aim-user-override";
    case Event::AimEquipmentSynced: return "aim-equipment-synced";
    case Event::AimStackStale: return "aim-stack-stale";
    case Event::InventoryResumeAttempted: return "inventory-resume-attempted";
    case Event::InventoryResumeReady: return "inventory-resume-ready";
    case Event::InventoryResumeCanceled: return "inventory-resume-canceled";
    case Event::InventoryResumeFallback: return "inventory-resume-fallback";
    case Event::InventoryResumeSynchronous: return "inventory-resume-synchronous";
    case Event::PlacementTickBudget: return "placement-tick-budget";
    case Event::ResumeForeignThread: return "resume-foreign-thread";
    case Event::ResumeReentrant: return "resume-reentrant";
    case Event::ResumeDuplicate: return "resume-duplicate";
    case Event::ResumePartialImage: return "resume-partial-image";
    case Event::ResumeExpired: return "resume-expired";
    case Event::ResumeOwnerChanged: return "resume-owner-changed";
    case Event::ResumeSerialMismatch: return "resume-serial-mismatch";
    case Event::ResumeStaleAim: return "resume-stale-aim";
    case Event::ResumeResourceUnavailable: return "resume-resource-unavailable";
    case Event::ResumeLifecycleStopped: return "resume-lifecycle-stopped";
    case Event::ResumeRuntimeUnavailable: return "resume-runtime-unavailable";
    case Event::ResumeDispatchSent: return "resume-dispatch-sent";
    case Event::ResumeDispatchQueued: return "resume-dispatch-queued";
    case Event::ResumeDispatchRejected: return "resume-dispatch-rejected";
    case Event::ResumeNativeSendObserved: return "resume-native-send-observed";
    case Event::Count: break;
    }
    return "unknown";
}

[[nodiscard]] constexpr char const* stageName(Stage stage) noexcept {
    switch (stage) {
    case Stage::Tick: return "tick";
    case Stage::Ray: return "ray";
    case Stage::Plan: return "plan";
    case Stage::Count: break;
    }
    return "unknown";
}

class ScopedTimer {
    Stage mStage;
    std::chrono::steady_clock::time_point mBegin;
public:
    explicit ScopedTimer(Stage stage) noexcept:
        mStage(stage),mBegin(std::chrono::steady_clock::now()) {}
    ~ScopedTimer() noexcept {
        auto const elapsed=std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-mBegin).count();
        counters().observe(mStage,elapsed>0?static_cast<std::uint64_t>(elapsed):0);
    }
    ScopedTimer(ScopedTimer const&)=delete;
    ScopedTimer& operator=(ScopedTimer const&)=delete;
};

} // namespace lholo::place::telemetry
