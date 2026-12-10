"""Static R16 contract. Native server and user-visible latency untested."""
from pathlib import Path
r=Path(__file__).resolve().parents[1]
executor=(r/'src/place/PlacementExecutor.cpp').read_text(encoding='utf-8')
hook=(r/'src/place/PlaceHelper.cpp').read_text(encoding='utf-8')
fixture=(r/'tests/manual_placement/LatencyChecks.h').read_text(encoding='utf-8')
telemetry=(r/'src/place/EasyPlaceTelemetry.h').read_text(encoding='utf-8')
checks={
    "20Hz native tick remains sole action runner":
        'LocalPlayerEasyPlaceHook' in hook and
        'detail::tickEasyPlace(*this);' in hook,
    "material HUD refresh moved after placement":
        hook.index('detail::tickEasyPlace(*this);') <
        hook.index('structure::detail::tickMaterialTracker(*this);'),
    "bounded and aggregated performance reporting":
        "snapshotIfDue(GetTickCount64(),active)" in hook and
        "EASYPLACE_R16_PERF" in hook and
        "now+5'000" in telemetry,
    "non-allocating atomic metrics":
        "std::array<std::atomic<std::uint64_t>" in telemetry and
        "fetch_add(" in telemetry,
    "timing limited to Tick Ray Plan scopes":
        all(f'Stage::{x}' in executor for x in ('Tick','Ray','Plan')),
    "aimed failure never arms a time-based negative cache":
        'kAimedOrientedFailureCacheMs' not in executor and
        'cacheFailedPlan(' not in executor,
    "plain full blocks and oriented targets retry without cached failure":
        'isFailedPlanCached(' not in executor and
        'resolveOrientedPlacement(' in executor,
    "changed target remains immediately eligible in fixture":
        'aimed=ProjectionTarget{{1,0,0}' in fixture and
        'planOutcomes[1]=true;' in fixture,
    "retry on next eligible action covered in fixture":
        'planOutcomes[0]=false;' in fixture and
        'tickEasyPlaceImpl(player);' in fixture,
    "500ms cell safety with no 40ms global floor":
        'kCellLockMs = 500' in executor and
        'kMinSendIntervalMs' not in executor,
    "authoritative server send path unchanged":
        'client->getPacketSender().sendToServer(packet)' in executor,
    "no direct world mutation":
        'region.setBlock(' not in executor and
        'setExtraBlock(' not in executor,
}
for name,valid in checks.items(): print(("PASS " if valid else "FAIL ")+name)
if not all(checks.values()):raise SystemExit(1)
print('EASYPLACE_R16_DIAGNOSTICS_CONTRACT_PASS checks='+str(len(checks))+' native_server=NOT_RUN')
