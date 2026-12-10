"""Static round-8 contract for ordinary Easy Place aim -> held-item latency.

This verifies source structure only. Native prediction, BDS/server acceptance,
the 20 Hz sampling limit and real-device latency remain NOT_RUN.
"""
from pathlib import Path
r = Path(__file__).resolve().parents[1]
executor = (r / 'src/place/PlacementExecutor.cpp').read_text(encoding='utf-8')
hook = (r / 'src/place/PlaceHelper.cpp').read_text(encoding='utf-8')
state_h = (r / 'src/place/PlacementState.h').read_text(encoding='utf-8')
state_cpp = (r / 'src/place/PlacementState.cpp').read_text(encoding='utf-8')
telemetry = (r / 'src/place/EasyPlaceTelemetry.h').read_text(encoding='utf-8')
fixture = (r / 'tests/manual_placement/Round8AimChecks.h').read_text(encoding='utf-8')

tick_start = executor.index('void tickEasyPlaceImpl')
early_start = executor.index('AimPrepare prepareOrdinaryAimSelection')
early_end = executor.index('void tickEasyPlaceImpl')
early = executor[early_start:early_end]
tick = executor[tick_start:]

checks = {
    "20Hz native tick remains the sole action runner":
        'LocalPlayerEasyPlaceHook' in hook and
        'detail::tickEasyPlace(*this);' in hook,
    "aim phase runs after queued-rotation ownership":
        tick.index('detail::rotationPlacementBusy(*player)')
        < tick.index('prepareOrdinaryAimSelection(*player, *target, tickNow)'),
    "aim phase runs before planning with no global send floor":
        tick.index('prepareOrdinaryAimSelection(*player, *target, tickNow)')
        < tick.index('resolveOrientedPlacement(') and
        'nextPlaceAt()' not in tick,
    "aim phase is ordinary Easy Place only":
        all(part in tick for part in
            ('bool const ordinaryEasyAim = placementState().enabled()',
             '!placementState().manualMode()',
             '!placementState().rangeEnabled()',
             '!placementState().easyMultiMode()')),
    "aim phase never dispatches a placement":
        'placeBlock(' not in early and 'sendToServer(packet)' not in early,
    "aim phase never mutates the inventory stack":
        'setItem(' not in early and 'mCount =' not in early,
    "backpack exchange keeps the server-synchronized transaction":
        'canSendAnotherInventorySwap(player, now' in early and
        'sendInventorySwap(found.slot, hotbarSlot' in early and
        'NormalTransaction' in executor,
    "empty-slot preselect defers and still announces equipment":
        'selectedBeforePreselect' in early and
        'aim.equipmentPending = true;' in early,
    "unsynced or unobserved items are never selected as ready":
        'findItemSlot(player, *target.block)' in early and
        'found.slot >= kHotbarSlots' in early,
    "no speculative selection across different targets":
        'bool sameAimTarget(' in executor and
        'aim.targetCell == packBlockPos(target.cell)' in executor,
    "deliberate manual slot changes are honoured":
        'aim.lastSelectedSlot' in early and 'aim.userOwned' in early and
        'Event::AimUserOverride' in early and
        'sameAimTarget(aim, *target) && aim.userOwned' in tick,
    "aim acquisition ends when the crosshair loses its target":
        'aim.observed = false;' in tick and 'aim.userOwned = false;' in tick,
    "selected real stack is revalidated before dispatch":
        'Event::AimStackStale' in tick and
        'ItemFind const verified = findItemSlot(*player, *target->block);' in tick and
        'verified.item->getAuxValue() != plannedAux' in tick and
        tick.index('ItemFind const verified = findItemSlot')
        < tick.index('ItemStack packetItem=*found.item;'),
    "stale aim writes are generation-guarded":
        'state.generation != mAimGeneration' in (r / 'src/place/PlacementState.cpp').read_text(encoding='utf-8') and
        '++mAimGeneration' in (r / 'src/place/PlacementState.cpp').read_text(encoding='utf-8'),
    "same-tick equipment announcement is preserved":
        'Event::AimEquipmentSynced' in tick and
        'sendEquipmentBeforeNativeBuild(*player,found.slot,*found.item)' in tick,
    "ordinary Easy stays at one placement per tick":
        'int const maxPerTick = manualPlacement ? 1' in tick and
        ': (multiPlacement ? placementState().easyPlaceMaxPerTick() : 1);' in tick,
    "no send floor, 500ms cell lock and 200ms swap retry retained":
        'kMinSendIntervalMs' not in executor and
        'kCellLockMs = 500' in executor and
        'kSwapRetryMs = 200' in executor,
    "aim state is transient and cleared on session/mode change":
        'mAimSelection = {};' in state_cpp and
        'clearAimSelection();' in state_cpp and
        'AimSelectionState' in state_h,
    "diagnostic is aggregated and rate limited":
        'aimSelMs[<50,<100,<250,<500,>=500]' in hook and
        'snapshotIfDue(GetTickCount64(),active)' in hook and
        'observeAimSelection' in telemetry,
    "fixture covers cooldown, failed plan, backpack, override and revalidation":
        all(part in fixture for part in
            ('zero-wait-hotbar', 'failed-plan-slab',
             'backpack-echo100-zero-wait', 'user override',
             'rotation ownership', 'stale placement')),
    "no render/WndProc/worker inventory path was added":
        'WndProc' not in early and 'Render' not in early and
        'std::thread' not in early,
}
for name, valid in checks.items():
    print(("PASS " if valid else "FAIL ") + name)
if not all(checks.values()):
    raise SystemExit(1)
print('EASYPLACE_R21_AIM_SELECTION_CONTRACT_PASS checks='
      + str(len(checks)) + ' native_server=NOT_RUN live_latency=NOT_RUN')
