from pathlib import Path
from fixture_toolchain import resolve_toolchain, environment, metadata
from fixture_source import SourceExtractor, decode_source
import subprocess,json,hashlib
import argparse
parser=argparse.ArgumentParser(description='Prove expired external status owners are retired; baseline must demonstrate the original regression.')
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--baseline', default='01fca5b0b50ab0e32617fed2a2caa50e5a6cfb87')
args=parser.parse_args()
root=args.out.resolve()
root.mkdir(parents=True,exist_ok=True)
repo=Path(__file__).resolve().parents[1]
baseline=subprocess.check_output(['git','show',args.baseline+':src/place/PlacementRotationDelivery.cpp'],cwd=repo)
(root/'PlacementRotationDelivery.cpp.before').write_bytes(baseline)
files={'before':root/'PlacementRotationDelivery.cpp.before','after':repo/'src/place/PlacementRotationDelivery.cpp'}
prefix=r'''
#include "place/FlexiblePlacementBridge.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <optional>
std::uint64_t clockMs=1000;
std::uint64_t GetTickCount64(){return clockMs;}
void traceFlexibleDelivery(char const*, ...) noexcept {}
struct PlacementState {
 bool e{},m{},r{},pro{}; std::uint64_t epoch=5;
 bool enabled()const{return e;}bool manualMode()const{return m;}bool rangeEnabled()const{return r;}
 bool easyMultiMode()const{return pro;}
 std::uint64_t manualInputEpoch()const{return epoch;}
 static PlacementState& getInstance(){static PlacementState s;return s;}
};
struct Pending {bool external=true;std::uint64_t expires=1250,epoch=5,ownerToken=44,ownerEpoch=6,worldGeneration=7;int dimension=0;};
std::optional<Pending> pending;std::mutex pendingMutex;std::atomic_bool available=true;
lholo::flexible_placement_abi::FlexiblePlacementStatusV2
'''
main=r'''
int checks=0,failures=0;
void ck(bool v,char const* name){++checks;if(!v){++failures;std::printf("FAIL %s\n",name);}}
int main(){
 pending=Pending{};auto live=lholo_flexible_placement_v2_get_status();ck(live.ownerToken==44,"live request kept");
 clockMs=1249;ck(lholo_flexible_placement_v2_get_status().ownerToken==44,"one millisecond before deadline kept");
 clockMs=1250;ck(lholo_flexible_placement_v2_get_status().ownerToken==0,"expired request not reported as competing owner");ck(!pending,"expired payload released without waiting for another queue call");
 clockMs=1000;pending=Pending{};PlacementState::getInstance().epoch=6;ck(lholo_flexible_placement_v2_get_status().ownerToken==0,"retired input epoch not reported busy");ck(!pending,"retired epoch payload released");
 PlacementState::getInstance().epoch=5;pending=Pending{};pending->external=false;clockMs=1400;lholo_flexible_placement_v2_get_status();ck(pending.has_value(),"status query must not cancel LHolo internal request");
 pending.reset();PlacementState::getInstance().e=true;ck(lholo_flexible_placement_v2_get_status().statusBits!=0,"actual LHolo mode still owns placement");
 std::printf("STATUS_EXPIRY checks=%d failures=%d\n",checks,failures);return failures?1:0;
}
'''
results={}
toolchain=resolve_toolchain()
for tag,p in files.items():
 out=root/('status-'+tag);out.mkdir(exist_ok=True)
 env=environment(toolchain,out)
 source_bytes=p.read_bytes()
 parts=SourceExtractor(decode_source(p),['status'])
 body=parts.function('status','lholo_flexible_placement_v2_get_status() noexcept {').text
 parts.finish('expiry_'+tag)
 (out/'test.cpp').write_text(prefix+body+main,encoding='utf-8')
 argv=[str(toolchain['clang_cl']),'/nologo','/std:c++20','/EHsc','/utf-8','/I'+str(repo/'src'),'test.cpp','/Fetest.exe']
 r=subprocess.run(argv,capture_output=True,cwd=out,env=env)
 (out/'build.log').write_bytes(r.stdout+r.stderr)
 if r.returncode:
  raise RuntimeError(f"{tag} compilation failed, see {out / 'build.log'}")
 r=subprocess.run([str(out/'test.exe')],capture_output=True,cwd=out,env=env)
 (out/'run.log').write_bytes(r.stdout+r.stderr)
 results[tag]={'exit':r.returncode,'output':(r.stdout+r.stderr).decode('utf-8',errors='replace'),
  'input_sha256':hashlib.sha256(source_bytes).hexdigest(),
  'extracted_sha256':hashlib.sha256(body.encode()).hexdigest(),
  'test_sha256':hashlib.sha256((out/'test.cpp').read_bytes()).hexdigest(),
  'toolchain':metadata(toolchain),'argv':argv}
 print(tag,results[tag])
(root/'STATUS_EXPIRY_RESULTS.json').write_text(json.dumps(results,indent=2))
expected = [
 'FAIL expired request not reported as competing owner',
 'FAIL expired payload released without waiting for another queue call',
 'FAIL retired input epoch not reported busy',
 'FAIL retired epoch payload released',
 'STATUS_EXPIRY checks=8 failures=4',
]
for tag, code, lines in [('before', 1, expected), ('after', 0, ['STATUS_EXPIRY checks=8 failures=0'])]:
 if results[tag]['exit'] != code or results[tag]['output'].splitlines() != lines:
  raise RuntimeError(f'Unexpected {tag} status regression result: {results[tag]}')
