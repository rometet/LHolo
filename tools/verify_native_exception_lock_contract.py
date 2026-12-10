"""Static checks for the two native exception uncertainty locks; not server QA."""
from pathlib import Path
import re

source = (Path(__file__).resolve().parents[1] / 'src/place/PlacementExecutor.cpp').read_text(encoding='utf-8')
immediate = source.split('detail::PlacementDispatchResult placeBlock(', 1)[1].split('// Candidate click points', 1)[0]
queued = source.split('executeNativeBuildRequestImpl(', 1)[1].split('} // namespace', 1)[0]
checks = {
    'immediate only after invoked native failure': re.search(
        r'if\s*\(!invoked\)\s*\{[^{}]*markPlaced\(target\.cell,GetTickCount64\(\)\);[^{}]*return detail::PlacementDispatchResult::Rejected;',
        immediate, re.S) is not None,
    'queued native catch releases guard before uncertain lock': re.search(
        r'result\s*=\s*detail::nativeBuildWithContext\([^;]+;\s*\}\s*catch\s*\(\.\.\.\)\s*\{[^{}]*executing\.store\(false,\s*std::memory_order_release\);\s*markPlaced\(cell,GetTickCount64\(\)\);[^{}]*throw;',
        queued, re.S) is not None,
    'queued interactive support rejected before queue': re.search(
        r'validRotationPlan\s*=.*?!region\.getBlock\(target\.at\)\.getBlockType\(\)\.isInteractiveBlock\(\).*?queueNativeBuild\(request\)',
        immediate, re.S) is not None,
    'queued interactive support rejected before native execution': re.search(
        r'if\s*\(!region\.getBlock\(cell\)\.isAir\(\).*?region\.getBlock\(support\)\.getBlockType\(\)\.isInteractiveBlock\(\).*?return reject\("target-support"\)',
        queued, re.S) is not None,
    'native candidate filters support before predictor': re.search(
        r'nativeCandidateEligible\(at, clickPos\).*?hitsRealSupportHalf\(at, face, clickPos\).*?getPlacementBlock\(',
        source.split('bool resolveOrientedPlacement(', 1)[1], re.S) is not None,
    'native deterministic shortcut filters support': 'matched || !nativeCandidateEligible(at, clickPos)' in source,
    'legacy comparator bypasses native-only candidate filter': re.search(
        r'nativeOnlyRoute\s*=\s*detail::qaNativeOnly\(\)\s*&&\s*!detail::qaLegacyComparator\(\);\s*auto const nativeCandidateEligible.*?return !nativeOnlyRoute \|\|',
        source.split('bool resolveOrientedPlacement(', 1)[1], re.S) is not None,
    'pending use stop retains dimension': 'it->dimension != static_cast<int>(player.getDimensionId())' in source
        and 'static_cast<int>(player.getDimensionId()),\n            sessionEpoch, GetTickCount64()+kBdsItemUseStopDelayMs' in source,
    'pending use stop retires on session reset': 'it->sessionEpoch != placementState().placementSessionEpoch()' in source
        and 'auto const sessionEpoch = placementState().placementSessionEpoch();' in source
        and 'mPlacementSessionEpoch.fetch_add(1, std::memory_order_acq_rel);' in
            (Path(__file__).resolve().parents[1] / 'src/place/PlacementState.cpp').read_text(encoding='utf-8'),
    'legacy sender still locks before wire': source.index('markPlaced(target.cell,GetTickCount64());\n        sendBdsUseAction')
        < source.index('sender.sendToServer(packet);', source.index('detail::PlacementDispatchResult placeBlock(')),
}
for name, ok in checks.items():
    print(f'{"PASS" if ok else "FAIL"} {name}')
if not all(checks.values()):
    raise SystemExit(1)
