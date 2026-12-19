"""Compile unchanged production bodies against explicit offline boundary doubles.

No Minecraft, BDS, native prediction implementation, or server acknowledgement
is exercised. Function bodies are extracted verbatim, with their SHA-256 saved.
"""
from pathlib import Path
from fixture_toolchain import resolve_toolchain, environment, metadata
from fixture_source import Boundary, SourceExtractor, decode_source
import argparse, hashlib, json, os, subprocess, time

parser=argparse.ArgumentParser()
parser.add_argument('--source',type=Path,default=Path(__file__).resolve().parents[1])
parser.add_argument('--out',type=Path,required=True)
args=parser.parse_args(); src=args.source.resolve(); out=args.out.resolve()
out.mkdir(parents=True,exist_ok=True)
source_path=src/'src/place/PlacementExecutor.cpp'
source_bytes=source_path.read_bytes()
text=decode_source(source_path)
extractor=SourceExtractor(text,[
    'Constants','PackBlockPos','ItemFind','InventoryFind','LifecycleStaging',
    'PredictionMatches','TickRangePlace','TickEasyPlace','PlannerSelect',
    'PlannerCandidates','PlannerResolve','Raycast','Swap','NativeRoute',
    'NativeTrait','Resume','Notify','InteractiveVisible','InteractiveSuppress'])
def section(name,start,end):
    return extractor.region(name,Boundary(start),Boundary(end)).text
# Boundaries deliberately include comments and exact signatures. Fail closed if
# source movement removes or duplicates one, rather than testing a handwritten copy.
parts=[section('Constants','constexpr int kHotbarSlots','std::int64_t packBlockPos'),
       section('PackBlockPos','std::int64_t packBlockPos','void consumeBrokenProjectionCells'),
       section('ItemFind','struct ItemFind','constexpr uchar kInvalidFace'),
       section('InventoryFind','// Find an inventory slot holding the item','// Server-synced slot exchange'),
       section('LifecycleStaging','// BDS item-use lifecycle staging','// Candidate click points'),
       section('PredictionMatches','bool placementPredictionMatches','bool resolveOrientedPlacement'),
       section('TickRangePlace','void tickRangePlaceImpl','void tickEasyPlaceImpl'),
       section('TickEasyPlace','void tickEasyPlaceImpl(\n    LocalPlayer& activePlayer','} // namespace\n')]
# Actual packet boundary uses the unchanged placeBlock body. The planner is a
# supplied outcome in scheduling tests; prediction state comparison is tested
# separately using the unchanged placementPredictionMatches body.
(out/'ConstantsBody.inc').write_text(parts[0],encoding='utf-8')
(out/'ExecutorBodies.inc').write_text('\n'.join(parts[1:]),encoding='utf-8')
planner_parts=[section('PlannerSelect','ProjectionTarget selectPlacementTarget','// Voxel raycast'),
               section('PlannerCandidates','template <class F>\nvoid forEachClickCandidate','// Read a serialized Bedrock'),
               section('PlannerResolve','bool resolveOrientedPlacement','void tickRangePlaceImpl')]
(out/'PlannerBody.inc').write_text('\n'.join(planner_parts),encoding='utf-8')
raycast_part=section('Raycast','std::optional<ProjectionTarget> findProjectionTarget(','// Predeclared: fast opaque classification')
(out/'RaycastBody.inc').write_text(raycast_part,encoding='utf-8')
swap_part=section('Swap','// Server-synced slot exchange','// A projected ghost cell')
(out/'SwapBody.inc').write_text(swap_part,encoding='utf-8')
native_route_part=(section('NativeRoute','bool canNativeBurstPlace(ProjectionTarget const& target) {','bool manualSerializedPlacementMatches')
                   +section('NativeTrait','// A portable trait: the fixture','// BDS item-use lifecycle staging'))
(out/'NativeRouteBody.inc').write_text(native_route_part,encoding='utf-8')
# Event-driven continuation: actual production gating and dispatch trigger,
# extracted with its immutable ticket checks. The inventory packet hook itself
# is a thin post-origin call and is covered by source review, not this fixture.
resume_part=section('Resume','// Capture value-only continuation context','// Which face of a cell')
(out/'ResumeBody.inc').write_text(resume_part,encoding='utf-8')
notify_part=section('Notify','void notifyInventorySlotApplied(', 'NativeBuildResult executeNativeBuildRequest(')
(out/'NotifyBody.inc').write_text(notify_part,encoding='utf-8')
interactive_use_part=(section('InteractiveVisible','bool queuedPlacementPathVisible(', 'ManualTargetStatus manualTargetStatusUnderCrosshair(')
                      +section('InteractiveSuppress','bool shouldSuppressInteractivePlacementUse(', 'bool shouldSuppressRepeatedTrapdoorUse('))
(out/'InteractiveUseBody.inc').write_text(interactive_use_part,encoding='utf-8')
extractor.finish('executor')
helper=decode_source(src/'src/place/PlaceHelper.cpp')
helper_extractor=SourceExtractor(helper,['StartBuildRegion'])
hook_signature="""GameModeStartBuildHook,
    ll::memory::HookPriority::Normal,
    GameMode,
    &GameMode::$startBuildBlock,
    void,
    ::BlockPos const& pos,
    uchar             face,
    ::HandSlot        handSlot
) {"""
hook_region=helper_extractor.function('StartBuildRegion',hook_signature).text
helper_extractor.finish('start_build')
hook_body=hook_region[len(hook_signature):-1].rstrip()
(out/'StartBuildBody.inc').write_text(hook_body,encoding='utf-8')
identity_extractor=SourceExtractor(decode_source(src/'src/block/BlockPlacementRules.h'),['BlockIdentity'])
identity=identity_extractor.region('BlockIdentity',Boundary('[[nodiscard]] inline std::string_view placeableBaseName'),Boundary('// Returns the stable identity')).text
identity_extractor.finish('identity')
(out/'BlockIdentity.inc').write_text(identity,encoding='utf-8')
(out/'extractions.json').write_text(json.dumps({
    'PlacementExecutor.cpp':extractor.metadata(),
    'PlaceHelper.cpp':helper_extractor.metadata(),
    'BlockPlacementRules.h':identity_extractor.metadata()},indent=2),encoding='utf-8')
toolchain=resolve_toolchain()
env=environment(toolchain,out)
fixture=Path(__file__).resolve().parents[1]/'tests/manual_placement/ExecutorFixture.cpp'
argv=[str(toolchain['clang_cl']),'/nologo','/std:c++20','/EHsc','/O2','/W4','/WX','/MD','/utf-8','/I'+str(src/'src'),'/I'+str(Path(__file__).resolve().parents[1]/'src'),'/I'+str(out),'/Fe:'+str(out/'executor-fixture.exe'),str(fixture),str(src/'src/place/PlacementState.cpp')]
t=time.perf_counter();r=subprocess.run(argv,cwd=out,env=env,capture_output=True)
(out/'build.log').write_bytes(r.stdout+r.stderr)
rec={'source':str(src),'input_sha256':hashlib.sha256(source_bytes).hexdigest(),'toolchain':metadata(toolchain),'commit':subprocess.check_output(['git','rev-parse','HEAD'],cwd=src,text=True).strip(), 'scope':'offline actual bodies, boundary doubles; NOT native prediction/BDS/server apply', 'body_sha256':[hashlib.sha256(p.encode()).hexdigest() for p in parts], 'planner_body_sha256':[hashlib.sha256(p.encode()).hexdigest() for p in planner_parts],'raycast_body_sha256':hashlib.sha256(raycast_part.encode()).hexdigest(), 'swap_body_sha256':hashlib.sha256(swap_part.encode()).hexdigest(),'native_route_body_sha256':hashlib.sha256(native_route_part.encode()).hexdigest(),'resume_body_sha256':hashlib.sha256(resume_part.encode()).hexdigest(),'notify_body_sha256':hashlib.sha256(notify_part.encode()).hexdigest(),'start_build_body_sha256':hashlib.sha256(hook_body.encode()).hexdigest(),'identity_body_sha256':hashlib.sha256(identity.encode()).hexdigest(), 'argv':argv,'build_exit':r.returncode,'build_seconds':time.perf_counter()-t}
if not r.returncode:
 t=time.perf_counter();r=subprocess.run([str(out/'executor-fixture.exe')],cwd=out,env=env,capture_output=True)
 (out/'run.log').write_bytes(r.stdout+r.stderr)
 rec.update(run_exit=r.returncode,run_seconds=time.perf_counter()-t,stdout=r.stdout.decode(errors='replace'),stderr=r.stderr.decode(errors='replace'),exe_sha256=hashlib.sha256((out/'executor-fixture.exe').read_bytes()).hexdigest())
 coverage=[json.loads(line.removeprefix('COVERAGE ')) for line in rec['stdout'].splitlines() if line.startswith('COVERAGE ')]
 if coverage:
  (out/'coverage.json').write_text(json.dumps(coverage,indent=2),encoding='utf-8');rec['coverage_rows']=len(coverage)
(out/'results.json').write_text(json.dumps(rec,indent=2),encoding='utf-8')
print(json.dumps(rec));raise SystemExit(r.returncode)
