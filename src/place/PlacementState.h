// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Placement-session ownership and synchronization. Callers use concrete
// operations; the underlying atomics, mutexes and mutable caches never escape
// this module.

#pragma once

#include "place/PlacementModes.h"
#include "place/HotbarPolicy.h"

#include <atomic>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>

namespace lholo::place::detail {

struct FailedPlanKey {
    std::int64_t cell;
    std::uint32_t runtimeId;
    int          itemAux;
    std::int64_t eyeX;
    std::int64_t eyeY;
    std::int64_t eyeZ;
    int          viewX;
    int          viewY;
    int          viewZ;
    // Negative results depend on real adjacent support states. A newly placed
    // support must permit a fresh search before the short retry TTL expires.
    std::uint64_t supportFingerprint{};

    bool operator==(FailedPlanKey const&) const = default;
};

struct FailedPlanKeyHash {
    std::size_t operator()(FailedPlanKey const& key) const noexcept {
        std::size_t result = std::hash<std::int64_t>{}(key.cell);
        auto const combine = [&result](auto value) {
            std::size_t const hash = std::hash<decltype(value)>{}(value);
            result ^= hash + 0x9e3779b9U + (result << 6U) + (result >> 2U);
        };
        combine(key.runtimeId);
        combine(key.itemAux);
        combine(key.eyeX);
        combine(key.eyeY);
        combine(key.eyeZ);
        combine(key.viewX);
        combine(key.viewY);
        combine(key.viewZ);
        combine(key.supportFingerprint);
        return result;
    }
};

struct InventorySwapReceipt {
    int sourceSlot{}, targetSlot{};
    int incomingAux{}, incomingCount{};
    int outgoingAux{}, outgoingCount{};
    std::uint64_t issuedAt{}, retryAt{};
    // Monotonic request identity. A later packet event may only continue the
    // exchange that is still the current receipt, never a superseded one.
    std::uint64_t serial{};
    // Value copies only; never fabricated IDs or retained engine stacks.
    int incomingItemId{}, incomingItemAux{};
    std::uint32_t incomingBlockId{};
    std::string incomingUserData{};
    int incomingNetKind{}, incomingNetId{};
    bool exactIdentityCaptured{};
};

// Immutable context captured when an ordinary-Easy backpack exchange is sent.
// It deliberately contains values only (no Player/Block/Projection pointers).
// An inventory packet is still not proof: the event path re-reads the live
// inventory, re-checks the owner/mode/world/aim and only then continues.
struct InventoryResumeTicket {
    std::uint64_t serial{};
    int sourceSlot{}, targetSlot{};
    int incomingAux{}, incomingCount{};
    std::uint64_t issuedAt{}, expiresAt{};
    int dimension{};
    std::uint8_t mode{};
    std::uint64_t playerRuntimeId{};
    std::int64_t aimCell{};
    std::uint32_t aimRuntimeId{};
    bool hasAim{};
    bool ordinaryEasy{};
    std::uint64_t inputEpoch{};
    int expectedSelectedSlot{-1};
    InventorySwapReceipt proof{}; // copied identity for final pre-dispatch validation
};

// Round 8: transient ordinary-Easy aim pre-selection. The aimed material may
// be selected before the placement send floor or the orientation planner
// allows a dispatch. This is per-world state, never persisted, and is cleared
// with the other transient placement pointers when the session changes.
struct AimSelectionState {
    // Crosshair target for which the last selection decision was made.
    bool          observed{};
    std::int64_t  targetCell{};
    std::uint32_t targetRuntimeId{};
    std::uint64_t targetFirstSeenAt{};
    // Hotbar slot selected locally for that target. equipmentPending means the
    // local selection has not yet been announced with MobEquipment; the
    // dispatch path must send it before any placement packet.
    int           selectedSlot{-1};
    int           selectedAux{-1};
    bool          equipmentPending{};
    // Selected slot observed at the end of the previous aim phase. Any change
    // between ticks is real input/another owner, not an LHolo selection.
    int           lastSelectedSlot{-1};
    // A real input/other owner changed the selected slot for this same target
    // after the pre-selection. The aim phase must not fight that choice.
    bool          userOwned{};
    std::optional<InventoryResumeTicket> swapTrace{}; // timing only; revalidated against the same live aim
    // Set by aimSelection(); a write carrying an older generation is dropped
    // after a mode/world reset so a read-modify-write cannot revive stale aim
    // state. Never persisted and not part of the decision fields.
    std::uint64_t generation{};
};

class PlacementState {
public:
    static PlacementState& getInstance();

    PlacementState(PlacementState const&)            = delete;
    PlacementState(PlacementState&&)                 = delete;
    PlacementState& operator=(PlacementState const&) = delete;
    PlacementState& operator=(PlacementState&&)      = delete;

    // Low-level session flags. They intentionally do not update the persisted
    // desired mode; production selection goes through setPlacementMode() or
    // applyModes(). They remain for the placement-session/fixture tests that
    // exercise individual flag transitions.
    [[nodiscard]] bool enabled() const;
    void setEnabled(bool enabled);
    [[nodiscard]] bool rangeEnabled() const;
    void setRangeEnabled(bool enabled);
    [[nodiscard]] bool manualMode() const;
    void setManualMode(bool manual);
    // Explicit high-speed easy-placement route. It implies enabled() but is
    // never inferred from the max-per-tick/column settings, so an old config
    // cannot silently escalate ordinary Easy Place.
    [[nodiscard]] bool easyMultiMode() const;
    // EasyMulti is armed by its mode but acts only during a physical RMB hold.
    // An admitted Flexible request owns the rest of that hold. Release rearms
    // the next press; other placement routes keep their existing ownership.
    [[nodiscard]] bool easyMultiPlacementActive() const noexcept {
        return enabled() && easyMultiMode() && !manualMode() && !rangeEnabled();
    }
    [[nodiscard]] bool easyMultiInputActive(bool physicalRightButtonDown) const noexcept {
        return physicalRightButtonDown && easyMultiPlacementActive()
            && !mEasyMultiExternalRequest.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool easyMultiExternalRequestActive() const noexcept {
        return mEasyMultiExternalRequest.load(std::memory_order_acquire);
    }
    void observeEasyMultiPhysicalInput(bool physicalRightButtonDown) noexcept {
        if (!physicalRightButtonDown)
            mEasyMultiExternalRequest.store(false, std::memory_order_release);
    }
    void noteEasyMultiExternalRequest(bool physicalRightButtonDown) noexcept {
        mEasyMultiExternalRequest.store(
            physicalRightButtonDown && easyMultiPlacementActive(), std::memory_order_release);
    }
    [[nodiscard]] PlacementModes modes() const;
    // Single effective mode derived from the three exclusive flags.
    [[nodiscard]] PlacementMode placementMode() const;
    // User intent, kept across a world transition. It differs from
    // placementMode() only while a transition is clearing the previous
    // world's input.
    [[nodiscard]] PlacementMode desiredMode() const;
    // Applies one exclusive mode and remembers it as the desired mode. This is
    // the path used by the settings load, the toggle hotkeys and the menu.
    // Returns true only when the effective mode changed.
    bool setPlacementMode(PlacementMode mode);
    // Keyboard-toggle semantics: the target route turns Off when it is already
    // the effective route, otherwise it replaces the current route. Returns the
    // newly applied mode, or nullopt for an invalid/Off target or no change.
    // The flag transition, desired-mode record and revision bump are performed
    // under one lock so a toggle cannot interleave with a menu snapshot.
    [[nodiscard]] std::optional<PlacementMode> toggleMode(PlacementMode target);
    // Applies a menu's complete mode choice only while its snapshot is current.
    // Also records the requested mode as the desired mode. Returns false only
    // for a stale snapshot; an accepted no-op returns true so callers can keep
    // the existing idempotent-apply contract.
    [[nodiscard]] bool applyModes(PlacementModes const& modes);
    [[nodiscard]] std::vector<std::string> manualPlacementAllowedItems() const;
    // Returns true only when a valid edit changed the stored list.
    bool setManualPlacementAllowedItems(std::vector<std::string> const& items);
    [[nodiscard]] bool manualPlacementItemAllowed(std::string_view itemId) const;
    [[nodiscard]] int radius() const;
    [[nodiscard]] int easyPlaceColumnDepth() const;
    [[nodiscard]] int easyPlaceMaxPerTick() const;
    void setEasyPlaceMaxPerTick(int count);
    void setEasyPlaceColumnDepth(int depth);
    void setRadius(int radius);
    [[nodiscard]] int autoPlacementBreakCooldownSeconds() const;
    void setAutoPlacementBreakCooldownSeconds(int seconds);

    [[nodiscard]] bool manualHeld() const;
    // Capture before inspecting the native receiver/target. Cancellation or a
    // mode transition invalidates that callback's later press publication.
    [[nodiscard]] std::uint64_t manualInputEpoch() const;
    // Starts one logical right-button press. Repeated Bedrock callbacks while
    // the same press is held are idempotent and must not reset repeat timing.
    [[nodiscard]] bool beginManualPress(std::uint64_t time, std::uint64_t inputEpoch);
    // A release keeps an unconsumed quick-tap request alive for the tick loop.
    void releaseManualPress();
    // Cancels both the held state and any unconsumed first-placement request.
    void cancelManualPress();
    void resetManualInput();
    [[nodiscard]] bool manualPlaceRequested() const;
    void setManualPlaceRequested(bool requested);
    [[nodiscard]] std::uint64_t manualPressAt() const;
    [[nodiscard]] std::uint64_t lastManualPlaceAt() const;
    void setLastManualPlaceAt(std::uint64_t time);

    // Retained as legacy state for offline compatibility; placement admission
    // no longer reads this timer. No production path arms it.
    [[nodiscard]] std::uint64_t nextPlaceAt() const;
    void setNextPlaceAt(std::uint64_t time);
    // Shared by ordinary-Easy tick, inventory continuation and delayed delivery.
    // Claim immediately before an action; failed/ambiguous native calls also
    // consume the tick. Queue admission and inventory exchanges do not.
    [[nodiscard]] bool claimOrdinaryPlacementTick(std::uint64_t tick);
    [[nodiscard]] std::uint64_t nextSwapAt() const;
    void setNextSwapAt(std::uint64_t time);
    // Stores the receipt, assigns its serial and retires any previous
    // continuation ticket. Returns the stored value so the caller can arm the
    // matching continuation ticket.
    InventorySwapReceipt recordInventorySwap(InventorySwapReceipt receipt);
    [[nodiscard]] std::optional<InventorySwapReceipt> pendingInventorySwap() const;
    void clearInventorySwap();
    void observeSwapDelay(InventorySwapReceipt const& receipt,std::uint64_t now);
    void observeSwapTimeout(InventorySwapReceipt const& receipt, std::uint64_t now);
    [[nodiscard]] std::uint64_t swapRetryWindow() const;
    void armInventoryResume(InventoryResumeTicket ticket);
    [[nodiscard]] std::optional<InventoryResumeTicket> inventoryResumeTicket() const;
    void clearInventoryResume();
    // Coalesces at most one client-thread continuation for the current ticket.
    // False means the request was superseded or already pending.
    bool requestInventoryResume(std::uint64_t serial);
    [[nodiscard]] std::uint64_t takeInventoryResumeRequest();

    // Round 7: transient hotbar recency for backpack exchange target choice.
    // It is world/session state, never persisted, and is cleared together with
    // the pending swap receipt by resetDimensionSession(). Values are
    // GetTickCount64 timestamps.
    static constexpr int kTrackedHotbarSlots = 9;
    [[nodiscard]] std::uint64_t hotbarSlotUsedAt(int slot) const;
    void recordMaterialUse(int item, std::uint64_t now) {
        std::lock_guard lock(mSessionCacheMutex);
        mMaterialHistory.record(item,now);
    }
    fast::MaterialHistory materialHistory() const {
        std::lock_guard lock(mSessionCacheMutex);
        return mMaterialHistory;
    }
    void noteHotbarSlotUsed(int slot, std::uint64_t time);

    // Round 8: ordinary-Easy aim pre-selection bookkeeping (see
    // AimSelectionState). The state is always empty while another placement
    // mode is active; writes from a stale generation are ignored.
    [[nodiscard]] AimSelectionState aimSelection() const;
    void setAimSelection(AimSelectionState state);
    void clearAimSelection();

    [[nodiscard]] bool recentPlacementActive(std::int64_t cell, std::uint64_t now) const;
    void recordRecentPlacement(std::int64_t cell, std::uint64_t now, std::uint64_t expiresAt,
                               std::optional<std::uint32_t> firstSlabTarget = std::nullopt);
    void observeMatchingSlabHalf(std::int64_t cell, std::uint32_t target);
    void observePlacementTick(std::uint64_t tick);
    void recordLocalPlacement(std::int64_t cell, std::uint64_t now, std::uint64_t tick);
    [[nodiscard]] bool consumeLocalPlacementRollback(std::int64_t cell, std::uint64_t destroyedAt, std::uint64_t now);
    [[nodiscard]] bool autoPlacementSuppressionsActive(std::uint64_t now);
    [[nodiscard]] bool autoPlacementSuppressed(std::int64_t cell, std::uint64_t now) const;
    void suppressAutoPlacement(std::int64_t cell, std::uint64_t expiresAt);
    [[nodiscard]] bool failedPlanCached(FailedPlanKey const& key, std::uint64_t now) const;
    void cacheFailedPlan(FailedPlanKey const& key, std::uint64_t now, std::uint64_t expiresAt);
    [[nodiscard]] std::size_t rangePlanCursor() const;
    void setRangePlanCursor(std::size_t cursor);

    [[nodiscard]] std::string aimedProjectedBlockName() const;
    void setAimedProjectedBlockName(std::string name);

    // Applies the remembered desired mode after the caller has finished
    // clearing the previous world. Returns true only when a mode changed.
    bool restoreDesiredMode();

    // Monotonic session boundary for pending ordinary use-on Stop actions;
    // unlike manualInputEpoch this does not change on a normal button release.
    [[nodiscard]] std::uint64_t placementSessionEpoch() const noexcept {
        return mPlacementSessionEpoch.load(std::memory_order_acquire);
    }
    void resetDimensionSession();
    void resetWorldSession();

private:
    PlacementState() = default;
    void invalidateManualInputLocked(bool resetTiming);
    // Caller holds mManualInputMutex. Retires pending input on a change and
    // bumps the mode revision so menu snapshots cannot resurrect old flags.
    bool applyModeLocked(PlacementMode mode);

    mutable std::mutex mManualInputMutex;
    std::atomic_uint64_t mManualInputEpoch{};
    std::atomic_uint64_t mPlacementSessionEpoch{};
    std::uint64_t mModesRevision{}; // Protected by mManualInputMutex.

    std::atomic_bool     mEnabled{false};
    std::atomic_bool     mEasyMultiMode{false};
    std::atomic_bool     mRangeEnabled{false};
    std::atomic_bool     mManualMode{false};
    std::atomic_bool     mEasyMultiExternalRequest{false};
    std::atomic_int      mDesiredMode{static_cast<int>(PlacementMode::Off)};
    std::atomic_bool     mManualHeld{false};
    std::atomic_bool     mManualPlaceRequested{false};
    std::atomic_uint64_t mManualPressAt{0};
    std::atomic_uint64_t mLastManualPlaceAt{0};
    std::atomic_int      mRadius{4};
    std::atomic_int      mEasyPlaceColumnDepth{1};
    std::atomic_int      mEasyPlaceMaxPerTick{1};
    std::atomic_int      mAutoPlacementBreakCooldownSeconds{10};
    std::atomic_uint64_t mNextPlaceAt{0};
    std::atomic_uint64_t mNextSwapAt{0};
    std::array<std::atomic_uint64_t, kTrackedHotbarSlots> mHotbarSlotUsedAt{};

    mutable std::mutex                               mSessionCacheMutex;
    struct RecentPlacement {
        std::uint64_t expiresAt{};
        std::uint64_t tick{};
        std::optional<std::uint32_t> firstSlabTarget{};
    };
    std::unordered_map<std::int64_t, RecentPlacement> mRecentPlacements;
    struct LocalPlacementProof {std::uint64_t at{},tick{},lastRollback{}; unsigned failures{}; bool applied{};};
    std::unordered_map<std::int64_t, LocalPlacementProof> mLocalPlacementProofs;
    std::uint64_t mObservedPlacementTick{};
    bool mOrdinaryPlacementTickClaimed{};
    std::uint64_t mOrdinaryPlacementTick{};
    std::optional<InventorySwapReceipt> mPendingInventorySwap;
    fast::MaterialHistory mMaterialHistory{};
    std::uint64_t mSwapWindowMs{200};
    std::optional<InventoryResumeTicket> mInventoryResume;
    std::uint64_t                        mInventorySwapSerial{};
    std::atomic_uint64_t                 mInventoryResumeRequested{0};
    AimSelectionState                  mAimSelection;
    std::uint64_t                      mAimGeneration{};
    std::unordered_map<std::int64_t, std::uint64_t> mAutoPlacementSuppressions;
    std::atomic_uint64_t                             mNextAutoPlacementSuppressionExpiry{0};
    std::unordered_map<FailedPlanKey, std::uint64_t, FailedPlanKeyHash> mFailedRangePlans;
    std::atomic_size_t mRangePlanCursor{0};

    mutable std::mutex       mManualPlacementItemsMutex;
    std::vector<std::string> mManualPlacementAllowedItems;

    mutable std::mutex mAimedProjectedBlockNameMutex;
    std::string        mAimedProjectedBlockName;
};

} // namespace lholo::place::detail
