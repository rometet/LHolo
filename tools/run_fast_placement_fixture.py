"""Compile the production natural-use router, picker, adapter and loop with LLVM."""
import argparse, hashlib, json, os, subprocess
from pathlib import Path
from fixture_toolchain import resolve_toolchain, environment, metadata
from fixture_source import Boundary, SourceExtractor, decode_source
root=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser()
parser.add_argument('--out',type=Path,default=root/'build/pro-fast')
args=parser.parse_args()
out=args.out.resolve()
out.mkdir(parents=True,exist_ok=True)
toolchain=resolve_toolchain()
env=environment(toolchain,out)
(out/'toolchain.json').write_text(json.dumps(metadata(toolchain),indent=2),encoding='utf-8')
fixture=root/'tests/manual_placement/FastPlacementFixture.cpp'
files=[fixture]+[root/'src/place'/f for f in ('FastPlacementSession.h','FastPlacementTarget.inl','FastPlacementExecutor.inl','NativeBuildRouting.h')]
helper=decode_source(root/'src/place/PlaceHelper.cpp')
helper_parts=SourceExtractor(helper,['route','held'])
route_text=helper_parts.region('route',Boundary('enum class FastCall'),Boundary('LL_TYPE_INSTANCE_HOOK(FastContinueObserver')).text
held_text=helper_parts.region('held',Boundary('void heldOpportunity'),Boundary('// Only run after the real input handler')).text
helper_parts.finish('fast_helper')
route=out/'FastRoute.inc'
route.write_text(route_text,encoding='utf-8')
executor=decode_source(root/'src/place/PlacementExecutor.cpp')
executor_parts=SourceExtractor(executor,['opportunity'])
opportunity_text=executor_parts.region('opportunity',Boundary('bool fast::canRoute'),Boundary('#endif')).text
executor_parts.finish('fast_executor')
opportunity=out/'FastOpportunity.inc'
opportunity.write_text(opportunity_text,encoding='utf-8')
held=out/'FastHeld.inc'
held.write_text(held_text,encoding='utf-8')
files.extend([opportunity,held,route,fixture.with_name("FastPreparationChecks.h")])
(out/'sources.json').write_text(json.dumps({p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in files},indent=2))
(out/'extractions.json').write_text(json.dumps({'helper':helper_parts.metadata(),'executor':executor_parts.metadata()},indent=2),encoding='utf-8')
subprocess.run([str(toolchain['clang_cl']),'/nologo','/std:c++20','/EHsc','/W4','/WX','/MD','/utf-8','/I'+str(root/'src'),'/I'+str(out),'/Fe:fast.exe',str(fixture)],cwd=out,env=env,check=True)
result=subprocess.run([str(out/'fast.exe')],cwd=out,capture_output=True)
(out/'run.log').write_bytes(result.stdout+result.stderr)
print((result.stdout+result.stderr).decode())
raise SystemExit(result.returncode)
