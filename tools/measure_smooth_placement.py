"""Compare identical production-extracted fixture scenarios, never real RTT/BDS.
The baseline snapshot is written only under the requested worktree build folder.
Baseline regression failures remain in results.json; they are not hidden as PASS.
"""
from pathlib import Path
import argparse
import json
import math
import os
import subprocess
import sys

p = argparse.ArgumentParser()
p.add_argument('--baseline', default='c9f8515')
p.add_argument('--out', type=Path, required=True)
a = p.parse_args()
repo = Path(__file__).resolve().parents[1]
out = a.out.resolve()
if not out.is_relative_to(repo / 'build'):
    p.error('--out must be inside this worktree build directory')
out.mkdir(parents=True, exist_ok=True)
commit = subprocess.check_output(['git', 'rev-parse', a.baseline], cwd=repo, text=True).strip()
snapshot = out / ('source-' + commit[:12])
# Read baseline production source, not a handwritten baseline algorithm. Headers
# not changed in this comparison resolve through the runner's explicit fallback.
files = ['src/place/PlacementExecutor.cpp', 'src/place/PlaceHelper.cpp',
         'src/place/PlacementState.cpp', 'src/place/PlacementState.h',
         'src/place/EasyPlaceTelemetry.h', 'src/block/BlockPlacementRules.h']
for name in files:
    target = snapshot / name
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(subprocess.check_output(['git', 'show', f'{commit}:{name}'], cwd=repo))
records = {}
for label, source in [('baseline', snapshot), ('candidate', repo)]:
    dest = out / label
    argv = [sys.executable, str(repo/'tools/run_placement_executor_fixture.py'),
            '--source', str(source), '--out', str(dest)]
    result = subprocess.run(argv, cwd=repo, capture_output=True)
    (out / (label+'-command.log')).write_bytes(result.stdout+result.stderr)
    record = json.loads((dest/'results.json').read_text(encoding='utf-8'))
    rows = [json.loads(line.removeprefix('SMOOTH_TIMING '))
            for line in record.get('stdout','').splitlines() if line.startswith('SMOOTH_TIMING ')]
    metrics = {}
    for key in ['aim_to_select_ms','aim_to_dispatch_ms','ready_to_dispatch_ms']:
        values = sorted(row[key] for row in rows)
        metrics[key] = {q: values[min(len(values)-1, math.ceil(len(values)*f)-1)] if values else None
                        for q, f in [('p50',.5),('p95',.95),('max',1)]}
    records[label] = {'source_commit':commit if label=='baseline' else record['commit'],
                      'command':argv, 'exit':result.returncode,
                      'regression_stderr':record.get('stderr',''), 'samples':len(rows),
                      'metrics':metrics, 'evidence':str(dest/'results.json')}
summary = {'scope':'OFFLINE identical supplied-geometry/slot-echo scenarios; BDS/native/RTT NOT_RUN',
           'baseline_note':'baseline intentionally runs current regression assertions; known failures are retained',
           'comparison':records}
(out/'comparison.json').write_text(json.dumps(summary,indent=2),encoding='utf-8')
print(json.dumps(summary,indent=2))
raise SystemExit(0 if records['candidate']['exit']==0 and records['baseline']['samples']==20 else 1)
