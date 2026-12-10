"""Source contract for zero artificial placement timers (not live BDS acceptance)."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
executor = (root / 'src/place/PlacementExecutor.cpp').read_text(encoding='utf-8')
rotation = (root / 'src/place/PlacementRotationDelivery.cpp').read_text(encoding='utf-8')
checks = {
    'no successful send floor': 'kMinSendIntervalMs' not in executor and 'setNextPlaceAt(' not in executor,
    'no stale global interval gate': 'nextPlaceAt()' not in executor and 'nextPlaceAt()' not in rotation and 'setNextPlaceAt(' not in rotation,
    'no negative-plan timer': 'isFailedPlanCached(' not in executor and 'cacheFailedPlan(' not in executor,
    'manual hold immediate': 'if (!allowed && placementState().manualHeld()) allowed = true;' in executor and 'lastManualPlaceAt() >=' not in executor,
    'manual pending click expiration preserved': 'kManualRequestTimeoutMs = 400' in executor,
    'swap retry preserved': 'kSwapRetryMs = 200' in executor,
    'per-tick action admission': 'if (state.easyMultiMode()) return true;' in executor and 'state.claimOrdinaryPlacementTick(' in executor,
    'same-cell lock preserved': 'if (recentlyPlaced(target->cell, now))' in executor and 'state.recentPlacementActive(p.cellKey,now)' in rotation,
    'native swap no demand timer': 'if (now < state.nextPlaceAt())' not in executor and 'tryNativePredictedSwap(player, found.slot, hotbarSlot)' in executor,
    'AuthInput ownership preserved': 'input.mItemUseTransaction.get() || input.mItemStackRequest.get()' in rotation,
    'user break cooldown retained': 'autoPlacementSuppressed(packBlockPos(target->cell), now)' in executor,
}
for name, passed in checks.items():
    print(f'{"PASS" if passed else "FAIL"} {name}')
if not all(checks.values()):
    raise SystemExit(1)
