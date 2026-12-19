"""Exercise the verbatim native context body with explicit SDK doubles."""
from pathlib import Path
from fixture_toolchain import resolve_toolchain, environment, metadata
from fixture_source import Boundary, SourceExtractor, decode_source
import argparse, hashlib, json, os, subprocess
p = argparse.ArgumentParser()
p.add_argument('--out', type=Path, required=True)
a = p.parse_args()
repo = Path(__file__).resolve().parents[1]
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=True)
source_path = repo / 'src/place/NativeBuildContext.cpp'
source_bytes = source_path.read_bytes()
source = decode_source(source_path)
parts = SourceExtractor(source, ['body'])
body = parts.region('body', Boundary('namespace lholo::place::detail {'), None).text
parts.finish('native_context')
(out / 'NativeContextBody.inc').write_text(body, encoding='utf-8')
toolchain = resolve_toolchain()
env = environment(toolchain, out)
argv = [str(toolchain['clang_cl']),'/nologo','/std:c++20','/EHsc','/O2','/W4','/WX','/MD','/utf-8','/I'+str(repo/'src'),'/I'+str(out),str(repo/'tests/manual_placement/NativeBuildContextFixture.cpp'),'/Fe:'+str(out/'context.exe')]
r = subprocess.run(argv, cwd=out, env=env, capture_output=True)
(out/'build.log').write_bytes(r.stdout+r.stderr)
record = {'input_sha256':hashlib.sha256(source_bytes).hexdigest(),'extracted_sha256':hashlib.sha256((out/'NativeContextBody.inc').read_bytes()).hexdigest(),'toolchain':metadata(toolchain),'commit':subprocess.check_output(['git','rev-parse','HEAD'],cwd=repo,text=True).strip(),'body_sha256':hashlib.sha256(body.encode()).hexdigest(),'argv':argv,'build_exit':r.returncode,'scope':'verbatim production body with SDK doubles; native/BDS NOT_RUN'}
if r.returncode == 0:
 r = subprocess.run([str(out/'context.exe')],cwd=out,env=env,capture_output=True)
 (out/'run.log').write_bytes(r.stdout+r.stderr)
 record.update(run_exit=r.returncode,output=(r.stdout+r.stderr).decode(errors='replace'),exe_sha256=hashlib.sha256((out/'context.exe').read_bytes()).hexdigest())
(out/'results.json').write_text(json.dumps(record,indent=2),encoding='utf-8')
print(json.dumps(record))
raise SystemExit(r.returncode)
