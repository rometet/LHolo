"""Compile the production natural-use router, picker, adapter and loop with LLVM."""
import hashlib, json, os, subprocess
from pathlib import Path
root=Path(__file__).resolve().parents[1]
out=root/'build/pro-fast'
out.mkdir(parents=True,exist_ok=True)
programs=Path(os.environ['ProgramFiles(x86)'])
vswhere=programs/'Microsoft Visual Studio/Installer/vswhere.exe'
studio=subprocess.check_output([str(vswhere),'-latest','-products','*','-requires',
    'Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath'],text=True).strip()
if not studio:
    raise SystemExit('MSVC x64 build tools are required')
def newest(paths):
    return max(paths,key=lambda p:tuple(map(int,p.name.split('.'))))
vc=newest(p for p in (Path(studio)/'VC/Tools/MSVC').glob('[0-9]*') if (p/'bin/Hostx64/x64/link.exe').exists())
sdk=programs/'Windows Kits/10'
ver=newest(p for p in (sdk/'Include').glob('10.*') if (sdk/'Lib'/p.name/'um/x64/kernel32.lib').exists()).name
env=dict(os.environ)
env['INCLUDE']=';'.join(map(str,[vc/'include']+[sdk/'Include'/ver/n for n in ('ucrt','shared','um','winrt')]))
env['LIB']=';'.join(map(str,[vc/'lib/x64']+[sdk/'Lib'/ver/n/'x64' for n in ('ucrt','um')]))
env['PATH']=str(vc/'bin/HostX64/x64')+';'+env['PATH']
env['TEMP']=env['TMP']=str(out)
fixture=root/'tests/manual_placement/FastPlacementFixture.cpp'
files=[fixture]+[root/'src/place'/f for f in ('FastPlacementSession.h','FastPlacementTarget.inl','FastPlacementExecutor.inl','NativeBuildRouting.h')]
helper=(root/'src/place/PlaceHelper.cpp').read_text(encoding='utf-8')
route=out/'FastRoute.inc'
route.write_text(helper[helper.index('enum class FastCall'):helper.index('LL_TYPE_INSTANCE_HOOK(FastContinueObserver')])
executor=(root/'src/place/PlacementExecutor.cpp').read_text(encoding='utf-8')
opportunity=out/'FastOpportunity.inc'
opportunity.write_text(executor[executor.index('bool fast::canRoute'):executor.index('#endif',executor.index('bool fast::canRoute'))])
held=out/'FastHeld.inc'
held.write_text(helper[helper.index('void heldOpportunity'):helper.index('// Only run after the real input handler')])
files.extend([opportunity,held,route,fixture.with_name("FastPreparationChecks.h"),root/'src/place/HotbarPolicy.h',root/'src/place/PlacementDirectionRules.h'])
(out/'sources.json').write_text(json.dumps({p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in files},indent=2))
subprocess.run([env.get('LHOLO_CLANG_CL','clang-cl.exe'),'/nologo','/std:c++20','/EHsc','/W4','/WX','/MD','/utf-8','/I'+str(root/'src'),'/I'+str(out),'/Fe:fast.exe',str(fixture)],cwd=out,env=env,check=True)
result=subprocess.run([str(out/'fast.exe')],cwd=out,capture_output=True)
(out/'run.log').write_bytes(result.stdout+result.stderr)
print((result.stdout+result.stderr).decode())
raise SystemExit(result.returncode)
