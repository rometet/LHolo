"""Exercise the verbatim native context body with explicit SDK doubles."""
from pathlib import Path
import argparse, hashlib, json, os, subprocess
p = argparse.ArgumentParser()
p.add_argument('--out', type=Path, required=True)
a = p.parse_args()
repo = Path(__file__).resolve().parents[1]
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=True)
source = (repo / 'src/place/NativeBuildContext.cpp').read_text(encoding='utf-8')
body = source[source.index('namespace lholo::place::detail {'):]
(out / 'NativeContextBody.inc').write_text(body, encoding='utf-8')
cl = Path(os.environ['LHOLO_CLANG_CL'])
vc = Path(r'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207')
sdk = Path(r'C:\Program Files (x86)\Windows Kits\10')
version = '10.0.26100.0'
env = dict(os.environ)
env['INCLUDE'] = ';'.join(map(str, [vc/'include'] + [sdk/'Include'/version/n for n in ('ucrt','shared','um','winrt')]))
env['LIB'] = ';'.join(map(str, [vc/'lib/x64'] + [sdk/'Lib'/version/n/'x64' for n in ('ucrt','um')]))
env['PATH'] = str(cl.parent)+';'+str(vc/'bin/HostX64/x64')+';'+env['PATH']
env['TEMP'] = env['TMP'] = str(out)
argv = [str(cl),'/nologo','/std:c++20','/EHsc','/O2','/W4','/WX','/MD','/utf-8','/I'+str(repo/'src'),'/I'+str(out),str(repo/'tests/manual_placement/NativeBuildContextFixture.cpp'),'/Fe:'+str(out/'context.exe')]
r = subprocess.run(argv, cwd=out, env=env, capture_output=True)
(out/'build.log').write_bytes(r.stdout+r.stderr)
record = {'commit':subprocess.check_output(['git','rev-parse','HEAD'],cwd=repo,text=True).strip(),'body_sha256':hashlib.sha256(body.encode()).hexdigest(),'argv':argv,'build_exit':r.returncode,'scope':'verbatim production body with SDK doubles; native/BDS NOT_RUN'}
if r.returncode == 0:
 r = subprocess.run([str(out/'context.exe')],cwd=out,env=env,capture_output=True)
 (out/'run.log').write_bytes(r.stdout+r.stderr)
 record.update(run_exit=r.returncode,output=(r.stdout+r.stderr).decode(errors='replace'),exe_sha256=hashlib.sha256((out/'context.exe').read_bytes()).hexdigest())
(out/'results.json').write_text(json.dumps(record,indent=2),encoding='utf-8')
print(json.dumps(record))
raise SystemExit(r.returncode)
