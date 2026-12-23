// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi

#include "place/PlacementState.h"
#include "place/ManualPlacementRules.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace lholo::place::detail {

PlacementState& PlacementState::getInstance() {
    static PlacementState instance;
    return instance;
}

bool PlacementState::enabled() const { return mEnabled.load(std::memory_order_acquire); }
void PlacementState::setEnabled(bool enabled) {
    std::lock_guard lock(mManualInputMutex);
    bool const changed = mEnabled.load(std::memory_order_relaxed) != enabled
        || (!enabled && mEasyMultiMode.load(std::memory_order_relaxed));
    if (!changed) return;
    mEnabled.store(enabled, std::memory_order_release);
    // Disabling the easy route must also disable its explicit high-speed
    // variant; enabling the ordinary flag never turns multi on by itself.
    if (!enabled) mEasyMultiMode.store(false, std::memory_order_release);
    invalidateManualInputLocked(true);
    ++mModesRevision;
}

bool PlacementState::easyMultiMode() const {
    return mEasyMultiMode.load(std::memory_order_acquire);
}

bool PlacementState::rangeEnabled() const { return mRangeEnabled.load(std::memory_order_acquire); }
void PlacementState::setRangeEnabled(bool enabled) {
    std::lock_guard lock(mManualInputMutex);
    if (mRangeEnabled.load(std::memory_order_relaxed) == enabled) return;
    mRangeEnabled.store(enabled, std::memory_order_release);
    invalidateManualInputLocked(true);
    ++mModesRevision;
}

bool PlacementState::manualMode() const { return mManualMode.load(std::memory_order_acquire); }
void PlacementState::setManualMode(bool manual) {
    std::lock_guard lock(mManualInputMutex);
    auto const changed = mManualMode.load(std::memory_order_relaxed) != manual;
    mManualMode.store(manual, std::memory_order_release);
    if (changed || !manual) invalidateManualInputLocked(true);
    if (changed) ++mModesRevision;
}

PlacementModes PlacementState::modes() const {
    std::lock_guard lock(mManualInputMutex);
    return {mEnabled.load(std::memory_order_relaxed), mManualMode.load(std::memory_order_relaxed),
        mRangeEnabled.load(std::memory_order_relaxed), mEasyMultiMode.load(std::memory_order_relaxed),
        mModesRevision};
}

PlacementMode PlacementState::placementMode() const {
    std::lock_guard lock(mManualInputMutex);
    return modeFromFlags(
        mEnabled.load(std::memory_order_relaxed),
        mRangeEnabled.load(std::memory_order_relaxed),
        mManualMode.load(std::memory_order_relaxed),
        mEasyMultiMode.load(std::memory_order_relaxed)
    );
}

PlacementMode PlacementState::desiredMode() const {
    return static_cast<PlacementMode>(mDesiredMode.load(std::memory_order_acquire));
}

bool PlacementState::applyModeLocked(PlacementMode mode) {
    auto const enabled = isEasyPlacementMode(mode);
    auto const multi = mode == PlacementMode::EasyMulti;
    auto const range = mode == PlacementMode::Range;
    auto const manual = mode == PlacementMode::Manual;
    if (mEnabled.load(std::memory_order_relaxed) == enabled
        && mEasyMultiMode.load(std::memory_order_relaxed) == multi
        && mRangeEnabled.load(std::memory_order_relaxed) == range
        && mManualMode.load(std::memory_order_relaxed) == manual) {
        return false;
    }
    mEnabled.store(enabled, std::memory_order_release);
    mEasyMultiMode.store(multi, std::memory_order_release);
    mRangeEnabled.store(range, std::memory_order_release);
    mManualMode.store(manual, std::memory_order_release);
    // Any effective mode change retires the old input, even if the manual flag
    // stays set while Range or Easy becomes the active executor route.
    invalidateManualInputLocked(true);
    // Round 8: a mode change also retires the previous aim decision, including
    // a manual override, so re-enabling Easy Place can select the aimed
    // material again at the current crosshair.
    clearAimSelection();
    ++mModesRevision;
    return true;
}

bool PlacementState::setPlacementMode(PlacementMode mode) {
    if (!isValidPlacementMode(static_cast<int>(mode))) mode = PlacementMode::Off;
    std::lock_guard lock(mManualInputMutex);
    mDesiredMode.store(static_cast<int>(mode), std::memory_order_release);
    return applyModeLocked(mode);
}

std::optional<PlacementMode> PlacementState::toggleMode(PlacementMode target) {
    if (target == PlacementMode::Off
        || !isValidPlacementMode(static_cast<int>(target))) {
        return std::nullopt;
    }
    std::lock_guard lock(mManualInputMutex);
    auto const current = modeFromFlags(
        mEnabled.load(std::memory_order_relaxed),
        mRangeEnabled.load(std::memory_order_relaxed),
        mManualMode.load(std::memory_order_relaxed),
        mEasyMultiMode.load(std::memory_order_relaxed)
    );
    // The high-speed key is a variant toggle, not an assisted-placement off
    // switch: pressing it again returns to ordinary Easy Place. Every other
    // route keeps the established on/off toggle semantics.
    auto const next = target == PlacementMode::EasyMulti
        ? (current == PlacementMode::EasyMulti ? PlacementMode::Easy
                                               : PlacementMode::EasyMulti)
        : (current == target ? PlacementMode::Off : target);
    if (!applyModeLocked(next)) return std::nullopt;
    mDesiredMode.store(static_cast<int>(next), std::memory_order_release);
    return next;
}

bool PlacementState::applyModes(PlacementModes const& modes) {
    std::lock_guard lock(mManualInputMutex);
    if (modes.revision != mModesRevision) return false;
    // A malformed snapshot can carry more than one flag. Persist and apply the
    // one mode the runtime actually uses instead of leaving two routes armed.
    auto const requested = modeFromFlags(
        modes.enabled, modes.range, modes.manual, modes.multi);
    // Only an effective change records the new intent. A no-op frame (for
    // example the all-off model built before a re-enable restore) must not
    // overwrite a desired mode that is waiting to be restored.
    if (applyModeLocked(requested)) {
        mDesiredMode.store(static_cast<int>(requested), std::memory_order_release);
    } else {
        // A malformed snapshot can request a second flag while the effective
        // mode stays the same (for example manual plus range). The route is
        // still Manual, but the stale press must not survive the rejected
        // transition; invalidate it without changing the persisted intent.
        bool const snapshotFlagsChanged =
            modes.enabled != mEnabled.load(std::memory_order_relaxed)
            || modes.range != mRangeEnabled.load(std::memory_order_relaxed)
            || modes.manual != mManualMode.load(std::memory_order_relaxed)
            || modes.multi != mEasyMultiMode.load(std::memory_order_relaxed);
        if (snapshotFlagsChanged) {
            invalidateManualInputLocked(true);
            ++mModesRevision;
        }
    }
    return true;
}

std::vector<std::string> PlacementState::manualPlacementAllowedItems() const {
    std::lock_guard lock(mManualPlacementItemsMutex);
    return mManualPlacementAllowedItems;
}

bool PlacementState::setManualPlacementAllowedItems(std::vector<std::string> const& items) {
    auto normalized = normalizeManualPlacementAllowedItems(items);
    if (!normalized) return false;
    {
        std::lock_guard lock(mManualPlacementItemsMutex);
        if (*normalized == mManualPlacementAllowedItems) return false;
        mManualPlacementAllowedItems = std::move(*normalized);
    }
    resetManualInput(); // An edit must never revive a pending click.
    return true;
}

bool PlacementState::manualPlacementItemAllowed(std::string_view itemId) const {
    auto normalized = normalizeManualPlacementItemId(itemId);
    if (!normalized) return false;
    std::lock_guard lock(mManualPlacementItemsMutex);
    return std::binary_search(
        mManualPlacementAllowedItems.begin(), mManualPlacementAllowedItems.end(), *normalized
    );
}

int PlacementState::radius() const { return mRadius.load(std::memory_order_relaxed); }
int PlacementState::easyPlaceColumnDepth() const {
    return mEasyPlaceColumnDepth.load(std::memory_order_relaxed);
}
void PlacementState::setEasyPlaceColumnDepth(int depth) {
    mEasyPlaceColumnDepth.store(std::clamp(depth, 1, 4), std::memory_order_release);
}
int PlacementState::easyPlaceMaxPerTick() const {
    return mEasyPlaceMaxPerTick.load(std::memory_order_relaxed);
}
void PlacementState::setEasyPlaceMaxPerTick(int count) {
    mEasyPlaceMaxPerTick.store(std::clamp(count, 1, 4), std::memory_order_release);
}
void PlacementState::setRadius(int radius) { mRadius.store(radius, std::memory_order_release); }

int PlacementState::autoPlacementBreakCooldownSeconds() const {
    return mAutoPlacementBreakCooldownSeconds.load(std::memory_order_relaxed);
}
void PlacementState::setAutoPlacementBreakCooldownSeconds(int seconds) {
    mAutoPlacementBreakCooldownSeconds.store(seconds, std::memory_order_release);
}

bool PlacementState::manualHeld() const { return mManualHeld.load(std::memory_order_acquire); }

std::uint64_t PlacementState::manualInputEpoch() const {
    return mManualInputEpoch.load(std::memory_order_acquire);
}

bool PlacementState::beginManualPress(std::uint64_t time, std::uint64_t inputEpoch) {
    std::lock_guard lock(mManualInputMutex);
    if (inputEpoch != mManualInputEpoch.load(std::memory_order_relaxed)
        || !mManualMode.load(std::memory_order_relaxed)
        || mManualHeld.load(std::memory_order_relaxed)) return false;
    mManualPressAt.store(time, std::memory_order_relaxed);
    mManualHeld.store(true, std::memory_order_release);
    mManualPlaceRequested.store(true, std::memory_order_release);
    return true;
}

void PlacementState::releaseManualPress() {
    std::lock_guard lock(mManualInputMutex);
    mManualHeld.store(false, std::memory_order_release);
}

void PlacementState::invalidateManualInputLocked(bool resetTiming) {
    mEasyMultiExternalRequest.store(false, std::memory_order_release);
    mManualHeld.store(false, std::memory_order_relaxed);
    mManualPlaceRequested.store(false, std::memory_order_release);
    if (resetTiming) {
        mManualPressAt.store(0, std::memory_order_relaxed);
        mLastManualPlaceAt.store(0, std::memory_order_release);
    }
    mManualInputEpoch.fetch_add(1, std::memory_order_release);
}

void PlacementState::cancelManualPress() {
    std::lock_guard lock(mManualInputMutex);
    invalidateManualInputLocked(false);
}

void PlacementState::resetManualInput() {
    std::lock_guard lock(mManualInputMutex);
    invalidateManualInputLocked(true);
}

bool PlacementState::manualPlaceRequested() const {
    return mManualPlaceRequested.load(std::memory_order_acquire);
}
void PlacementState::setManualPlaceRequested(bool requested) {
    mManualPlaceRequested.store(requested, std::memory_order_release);
}

std::uint64_t PlacementState::manualPressAt() const {
    return mManualPressAt.load(std::memory_order_acquire);
}

std::uint64_t PlacementState::lastManualPlaceAt() const {
    return mLastManualPlaceAt.load(std::memory_order_acquire);
}
void PlacementState::setLastManualPlaceAt(std::uint64_t time) {
    mLastManualPlaceAt.store(time, std::memory_order_release);
}

std::uint64_t PlacementState::nextPlaceAt() const {
    return mNextPlaceAt.load(std::memory_order_acquire);
}
void PlacementState::setNextPlaceAt(std::uint64_t time) {
    mNextPlaceAt.store(time, std::memory_order_release);
}

bool PlacementState::claimOrdinaryPlacementTick(std::uint64_t tick) {
    std::lock_guard lock(mSessionCacheMutex);
    if (mOrdinaryPlacementTickClaimed && tick <= mOrdinaryPlacementTick) return false;
    mOrdinaryPlacementTickClaimed = true;
    mOrdinaryPlacementTick = tick;
    return true;
}

std::uint64_t PlacementState::nextSwapAt() const {
    return mNextSwapAt.load(std::memory_order_acquire);
}
void PlacementState::setNextSwapAt(std::uint64_t time) {
    mNextSwapAt.store(time, std::memory_order_release);
}
InventorySwapReceipt PlacementState::recordInventorySwap(InventorySwapReceipt receipt) {
    std::lock_guard lock(mSessionCacheMutex);
    if (receipt.serial == 0) {
        ++mInventorySwapSerial;
        if (mInventorySwapSerial == 0) ++mInventorySwapSerial;
        receipt.serial = mInventorySwapSerial;
    }
    mPendingInventorySwap = receipt;
    // A new exchange supersedes every continuation captured for the old one.
    mInventoryResume.reset();
    mInventoryResumeRequested.store(0, std::memory_order_release);
    return receipt;
}
std::optional<InventorySwapReceipt> PlacementState::pendingInventorySwap() const {
    std::lock_guard lock(mSessionCacheMutex);
    return mPendingInventorySwap;
}
void PlacementState::observeSwapDelay(InventorySwapReceipt const& receipt,std::uint64_t now) {
    std::lock_guard lock(mSessionCacheMutex);
    if(!mPendingInventorySwap || receipt.serial!=mPendingInventorySwap->serial
        || now<=receipt.issuedAt) return;
    // Measure inventory confirmation delay, not network RTT. Grow immediately
    // for slow replies, recover gradually when replies arrive faster again.
    auto const sample=std::min<std::uint64_t>(now-receipt.issuedAt,450)+50;
    mSwapWindowMs=std::max<std::uint64_t>(200,std::max(sample,(3*mSwapWindowMs+sample)/4));
}
void PlacementState::observeSwapTimeout(InventorySwapReceipt const& receipt,std::uint64_t now) {
    std::lock_guard lock(mSessionCacheMutex);
    if (!mPendingInventorySwap || receipt.serial!=mPendingInventorySwap->serial
        || now<receipt.retryAt || receipt.retryAt<=receipt.issuedAt) return;
    // Repeated timeouts otherwise keep the initial 200 ms window forever:
    // a late confirmation can arrive after its receipt was superseded.
    // Only the next unconfirmed exchange backs off. Proof always wins.
    mSwapWindowMs=std::min<std::uint64_t>(500,mSwapWindowMs+mSwapWindowMs/2);
}
std::uint64_t PlacementState::swapRetryWindow() const {
    std::lock_guard lock(mSessionCacheMutex);
    return mSwapWindowMs;
}
void PlacementState::clearInventorySwap() {
    std::lock_guard lock(mSessionCacheMutex);
    mPendingInventorySwap.reset();
    mInventoryResume.reset();
    mInventoryResumeRequested.store(0, std::memory_order_release);
    // The retry floor belongs to an unconfirmed receipt. Never let it
    // outlive the receipt: a completed exchange must resume immediately.
    mNextSwapAt.store(0, std::memory_order_release);
}

void PlacementState::armInventoryResume(InventoryResumeTicket ticket) {
    std::lock_guard lock(mSessionCacheMutex);
    if (!mPendingInventorySwap || ticket.serial == 0
        || mPendingInventorySwap->serial != ticket.serial) return;
    mInventoryResume = ticket;
    mInventoryResumeRequested.store(0, std::memory_order_release);
}

std::optional<InventoryResumeTicket> PlacementState::inventoryResumeTicket() const {
    std::lock_guard lock(mSessionCacheMutex);
    return mInventoryResume;
}

void PlacementState::clearInventoryResume() {
    std::lock_guard lock(mSessionCacheMutex);
    mInventoryResume.reset();
    mInventoryResumeRequested.store(0, std::memory_order_release);
}

bool PlacementState::requestInventoryResume(std::uint64_t serial) {
    std::lock_guard lock(mSessionCacheMutex);
    if (!mInventoryResume || mInventoryResume->serial != serial) return false;
    std::uint64_t expected = 0;
    return mInventoryResumeRequested.compare_exchange_strong(
        expected, serial, std::memory_order_acq_rel, std::memory_order_acquire);
}

std::uint64_t PlacementState::takeInventoryResumeRequest() {
    return mInventoryResumeRequested.exchange(0, std::memory_order_acq_rel);
}

AimSelectionState PlacementState::aimSelection() const {
    std::lock_guard lock(mSessionCacheMutex);
    auto result = mAimSelection;
    result.generation = mAimGeneration;
    return result;
}

void PlacementState::setAimSelection(AimSelectionState state) {
    std::lock_guard lock(mSessionCacheMutex);
    // A mode/world reset that happened after the caller's read must win.
    if (state.generation != mAimGeneration) return;
    mAimSelection = state;
}

void PlacementState::clearAimSelection() {
    std::lock_guard lock(mSessionCacheMutex);
    ++mAimGeneration;
    mAimSelection = {};
}

std::uint64_t PlacementState::hotbarSlotUsedAt(int slot) const {
    if (slot < 0 || slot >= kTrackedHotbarSlots) return 0;
    return mHotbarSlotUsedAt[static_cast<std::size_t>(slot)].load(
        std::memory_order_acquire);
}

void PlacementState::noteHotbarSlotUsed(int slot, std::uint64_t time) {
    if (slot < 0 || slot >= kTrackedHotbarSlots) return;
    mHotbarSlotUsedAt[static_cast<std::size_t>(slot)].store(
        time, std::memory_order_release);
}

bool PlacementState::recentPlacementActive(std::int64_t cell, std::uint64_t now) const {
    std::lock_guard lock(mSessionCacheMutex);
    auto const proof=mLocalPlacementProofs.find(cell);
    if(proof!=mLocalPlacementProofs.end()) {
        if(proof->second.applied)return proof->second.tick==mObservedPlacementTick;
        if(proof->second.lastRollback>=proof->second.at && proof->second.lastRollback
            && proof->second.tick==mObservedPlacementTick)return true;
    }
    auto const found = mRecentPlacements.find(cell);
    return found != mRecentPlacements.end() && now < found->second.expiresAt;
}

void PlacementState::observeMatchingSlabHalf(std::int64_t cell, std::uint32_t target) {
    std::lock_guard lock(mSessionCacheMutex);
    auto const it = mRecentPlacements.find(cell);
    // Only the first click can release its lock on a matching half. A merge
    // that is still awaiting a server update must never unlock itself.
    if (it != mRecentPlacements.end() && it->second.firstSlabTarget == target
        && it->second.tick < mObservedPlacementTick)
        mRecentPlacements.erase(it);
}

void PlacementState::recordRecentPlacement(
    std::int64_t  cell,
    std::uint64_t now,
    std::uint64_t expiresAt,
    std::optional<std::uint32_t> firstSlabTarget
) {
    std::lock_guard lock(mSessionCacheMutex);
    if (mRecentPlacements.size() > 256) {
        for (auto it = mRecentPlacements.begin(); it != mRecentPlacements.end();) {
            it = now >= it->second.expiresAt ? mRecentPlacements.erase(it) : std::next(it);
        }
    }
    mRecentPlacements[cell] = {expiresAt, mObservedPlacementTick, firstSlabTarget};
    if(auto it=mLocalPlacementProofs.find(cell);it!=mLocalPlacementProofs.end())it->second.applied=false;
}

void PlacementState::observePlacementTick(std::uint64_t tick) {
    std::lock_guard lock(mSessionCacheMutex);
    mObservedPlacementTick=tick;
}

void PlacementState::recordLocalPlacement(std::int64_t cell,std::uint64_t now,std::uint64_t tick) {
    std::lock_guard lock(mSessionCacheMutex);
    if(mLocalPlacementProofs.size()>256) {
        for(auto it=mLocalPlacementProofs.begin();it!=mLocalPlacementProofs.end();) {
            if(now>=it->second.at && now-it->second.at>2000)it=mLocalPlacementProofs.erase(it);
            else ++it;
        }
    }
    auto& proof=mLocalPlacementProofs[cell];
    if(now<proof.lastRollback || now-proof.lastRollback>2000)proof.failures=0;
    proof.at=now;proof.tick=tick;proof.applied=true;
    mObservedPlacementTick=tick;
}

bool PlacementState::consumeLocalPlacementRollback(std::int64_t cell,std::uint64_t destroyedAt,std::uint64_t now) {
    std::lock_guard lock(mSessionCacheMutex);
    auto it=mLocalPlacementProofs.find(cell);
    if(it==mLocalPlacementProofs.end())return false;
    auto& proof=it->second;
    // A recent proven local image followed by air is a rollback candidate,
    // not a server ACK. Older breaks keep the normal user break cooldown.
    if(!proof.applied || destroyedAt<proof.at || destroyedAt-proof.at>1000)return false;
    if(proof.lastRollback==0 || destroyedAt<proof.lastRollback || destroyedAt-proof.lastRollback>2000)
        proof.failures=0;
    proof.lastRollback=destroyedAt;
    if(proof.failures<3)++proof.failures;
    proof.applied=false;
    auto const delay=proof.failures==1?0u:proof.failures==2?150u:500u;
    mRecentPlacements[cell]={now+delay};
    return true;
}

bool PlacementState::autoPlacementSuppressionsActive(std::uint64_t now) {
    auto const nextExpiry = mNextAutoPlacementSuppressionExpiry.load(std::memory_order_acquire);
    if (nextExpiry == 0) return false;
    // The earliest active expiry provides the empty/common fast path and avoids
    // scanning the sparse map every tick while every entry is still active.
    if (now < nextExpiry) return true;

    std::lock_guard lock(mSessionCacheMutex);
    std::uint64_t earliest{};
    for (auto it = mAutoPlacementSuppressions.begin(); it != mAutoPlacementSuppressions.end();) {
        if (now >= it->second) {
            it = mAutoPlacementSuppressions.erase(it);
            continue;
        }
        if (earliest == 0 || it->second < earliest) earliest = it->second;
        ++it;
    }
    mNextAutoPlacementSuppressionExpiry.store(earliest, std::memory_order_release);
    return earliest != 0;
}

bool PlacementState::autoPlacementSuppressed(std::int64_t cell, std::uint64_t now) const {
    std::lock_guard lock(mSessionCacheMutex);
    auto const found = mAutoPlacementSuppressions.find(cell);
    return found != mAutoPlacementSuppressions.end() && now < found->second;
}

void PlacementState::suppressAutoPlacement(std::int64_t cell, std::uint64_t expiresAt) {
    std::lock_guard lock(mSessionCacheMutex);
    mAutoPlacementSuppressions[cell] = expiresAt;
    auto const nextExpiry = mNextAutoPlacementSuppressionExpiry.load(std::memory_order_relaxed);
    if (nextExpiry == 0 || expiresAt < nextExpiry) {
        mNextAutoPlacementSuppressionExpiry.store(expiresAt, std::memory_order_release);
    }
}

bool PlacementState::failedPlanCached(FailedPlanKey const& key, std::uint64_t now) const {
    std::lock_guard lock(mSessionCacheMutex);
    auto const found = mFailedRangePlans.find(key);
    return found != mFailedRangePlans.end() && now < found->second;
}

void PlacementState::cacheFailedPlan(
    FailedPlanKey const& key,
    std::uint64_t        now,
    std::uint64_t        expiresAt
) {
    std::lock_guard lock(mSessionCacheMutex);
    if (mFailedRangePlans.size() > 256) {
        for (auto it = mFailedRangePlans.begin(); it != mFailedRangePlans.end();) {
            it = now >= it->second ? mFailedRangePlans.erase(it) : std::next(it);
        }
    }
    mFailedRangePlans[key] = expiresAt;
}

std::string PlacementState::aimedProjectedBlockName() const {
    std::lock_guard lock(mAimedProjectedBlockNameMutex);
    return mAimedProjectedBlockName;
}

std::size_t PlacementState::rangePlanCursor() const {
    return mRangePlanCursor.load(std::memory_order_acquire);
}

void PlacementState::setRangePlanCursor(std::size_t cursor) {
    mRangePlanCursor.store(cursor, std::memory_order_release);
}

void PlacementState::setAimedProjectedBlockName(std::string name) {
    std::lock_guard lock(mAimedProjectedBlockNameMutex);
    mAimedProjectedBlockName = std::move(name);
}

void PlacementState::resetDimensionSession() {
    // Retire pending use-on lifecycle actions even if the engine reuses the
    // same player/Level pointers and dimension when a world session changes.
    mPlacementSessionEpoch.fetch_add(1, std::memory_order_acq_rel);
    resetManualInput();
    mNextPlaceAt.store(0, std::memory_order_release);
    mNextSwapAt.store(0, std::memory_order_release);
    for (auto& usedAt : mHotbarSlotUsedAt) {
        usedAt.store(0, std::memory_order_release);
    }
    mRangePlanCursor.store(0, std::memory_order_release);
    mNextAutoPlacementSuppressionExpiry.store(0, std::memory_order_release);
    {
        std::lock_guard lock(mSessionCacheMutex);
        mRecentPlacements.clear();
        mLocalPlacementProofs.clear();
        mObservedPlacementTick=0;
        mOrdinaryPlacementTickClaimed = false;
        mOrdinaryPlacementTick = 0;
        mMaterialHistory = {};
        mSwapWindowMs = 200;
        mPendingInventorySwap.reset();
        mInventoryResume.reset();
        mInventoryResumeRequested.store(0, std::memory_order_release);
        ++mAimGeneration;
        mAimSelection = {};
        mAutoPlacementSuppressions.clear();
        mFailedRangePlans.clear();
    }
    setAimedProjectedBlockName({});
}

bool PlacementState::restoreDesiredMode() {
    std::lock_guard lock(mManualInputMutex);
    return applyModeLocked(desiredMode());
}

void PlacementState::resetWorldSession() {
    {
        std::lock_guard lock(mManualInputMutex);
        mEnabled.store(false, std::memory_order_release);
        mEasyMultiMode.store(false, std::memory_order_release);
        mRangeEnabled.store(false, std::memory_order_release);
        mManualMode.store(false, std::memory_order_release);
        invalidateManualInputLocked(true);
        // Even a previously disabled model may contain a new user choice.
        // Retirement must reject it rather than enabling the next session.
        ++mModesRevision;
    }
    // Clear everything that points at the previous world. The desired mode is
    // deliberately left untouched: the world-exit caller restores it with
    // restoreDesiredMode() only after this transient state is gone, so a stale
    // placement queue can never be revived together with the preference.
    resetDimensionSession();
}

} // namespace lholo::place::detail
