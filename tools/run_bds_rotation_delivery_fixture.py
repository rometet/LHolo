"""Exercise production queue/status/dispatch bodies with SDK boundary doubles.
This is an offline regression test; it is not BDS acceptance.
"""
from pathlib import Path
from fixture_toolchain import resolve_toolchain, environment, metadata
from fixture_source import Boundary, SourceExtractor, decode_source
import argparse,hashlib,json,os,subprocess
parser=argparse.ArgumentParser();parser.add_argument('--out',type=Path,required=True);parser.add_argument('--interactive-only',action='store_true');args=parser.parse_args()
repo=Path(__file__).resolve().parents[1];out=args.out.resolve();out.mkdir(parents=True,exist_ok=True)
source_path=repo/'src/place/PlacementRotationDelivery.cpp'
source_bytes=source_path.read_bytes()
s=decode_source(source_path)
extractor=SourceExtractor(s,['Decls','Hook','Queue','Exports'])
decls_start=extractor.position(Boundary('struct PendingRotation'),label='Decls start')
decls_end=extractor.position(Boundary('LL_TYPE_INSTANCE_HOOK'),label='Decls end')
extractor.add('Decls',decls_start,decls_end)
hook_marker=',Packet& packet) {'
start=extractor.position(Boundary(hook_marker),label='Hook start')+len(hook_marker)
end=extractor.block_end(start-1)-1
extractor.add('Hook',start,end)
exportstart=extractor.position(Boundary('extern "C" __declspec(dllexport)\nstd::uint32_t lholo_flexible_placement_v1_get_status('),scope_start=end,label='Exports start')
exportend=extractor.position(Boundary('bool queueRotationPlacement'),scope_start=exportstart,label='Queue start')
namespace_marker='namespace lholo::place::detail {'
opening=extractor.position(Boundary(namespace_marker),label='Placement namespace')+len(namespace_marker)-1
queueend=extractor.block_end(opening)-1
extractor.add('Queue',exportend,queueend)
extractor.add('Exports',exportstart,exportend)
parts={name:item.text for name,item in extractor.finish('bds').items()}
for name,text in parts.items():(out/('RotationDelivery'+name+'.inc')).write_text(text,encoding='utf-8')
(out/'extractions.json').write_text(json.dumps(extractor.metadata(),indent=2),encoding='utf-8')
toolchain=resolve_toolchain()
env=environment(toolchain,out)
cmd=[str(toolchain['clang_cl']),'/nologo','/std:c++20','/EHsc','/utf-8','/I'+str(repo/'src'),'/I'+str(out),str(repo/'tests/manual_placement/BdsRotationDeliveryFixture.cpp'),str(repo/'src/place/PlacementState.cpp'),'/Fe'+str(out/'delivery.exe')]
r=subprocess.run(cmd,cwd=out,env=env,capture_output=True);(out/'build.log').write_bytes(r.stdout+r.stderr)
result={'input_sha256':hashlib.sha256(source_bytes).hexdigest(),
 'source_sha256':hashlib.sha256(s.encode()).hexdigest(),
 'extracted_sha256':{name:hashlib.sha256((out/('RotationDelivery'+name+'.inc')).read_bytes()).hexdigest() for name in parts},
 'toolchain':metadata(toolchain),'build_exit':r.returncode,'boundary':'SDK/network doubles; BDS NOT_RUN'}
if not r.returncode:
 r=subprocess.run([str(out/'delivery.exe')]+(['--interactive-only'] if args.interactive_only else []),cwd=out,capture_output=True);(out/'run.log').write_bytes(r.stdout+r.stderr)
 result.update(run_exit=r.returncode,output=r.stdout.decode(errors='replace'))
(out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result));raise SystemExit(r.returncode)
