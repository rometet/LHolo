"""Generate the verbatim render-contract fixtures used by LHoloRenderContractTests.

Every include written here is extracted from production source (or from the
pinned baseline commit) rather than retyped, so the test cannot silently drift
away from the code it claims to check. The historical intermediate commit that
the original fixture used for the "opacity stage" proxy body is not present in
this repository's object store, so the test now compares the pinned baseline
body directly against the current body. That covers strictly more differences
(alpha base, 5% floor, per-face shading and opaque-only occlusion) than the
intermediate comparison did.

Run from the repository root: python tools/Prepare-RenderFixesFixtures.py
"""

from pathlib import Path
import hashlib
import json
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/generated/render-contract'
OUT.mkdir(parents=True, exist_ok=True)
BASE = '7247d5476f4478bfcd8387fa1ba2fdc3c16ca978'
builder = 'src/projection/mesh/ProjectionSectionBuilder.cpp'
renderer = 'src/projection/mesh/ProjectionRenderer.cpp'
placement = 'src/projection/world/ProjectionPlacement.cpp'
NATIVE_ADMISSION = '    resourcepacks::state().submitted(resourcepacks::Domain::Projection);\n'


def extract(s, signature):
    start = s.rindex(signature)
    opening = s.index('{', start)
    depth, end = 1, opening + 1
    while depth:
        depth += (s[end] == '{') - (s[end] == '}')
        end += 1
    return s[start:end]


def expression(s, start, end):
    a = s.index(start)
    return s[a:s.index(end, a) + len(end)]


def balanced_call(s, marker):
    start = s.index(marker)
    opening = s.index('(', start)
    depth = 0
    for index in range(opening, len(s)):
        if s[index] == '(':
            depth += 1
        elif s[index] == ')':
            depth -= 1
            if depth == 0:
                return s[start:index + 1]
    raise AssertionError('unbalanced call: ' + marker)


def base_source(path):
    try:
        return subprocess.check_output(
            ['git', '-C', str(ROOT), 'show', BASE + ':' + path],
            stderr=subprocess.PIPE,
        ).decode('utf-8')
    except subprocess.CalledProcessError as error:
        raise SystemExit(
            'baseline blob unavailable for ' + path + ' at ' + BASE
            + '; fetch the pinned baseline commit before generating fixtures'
        ) from error


current = (ROOT / builder).read_text(encoding='utf-8-sig')
base = base_source(builder)
for label, source in [('Current', current), ('Baseline', base)]:
    color = extract(source, 'std::vector<std::size_t> buildPraxisCompatLiquidSectionData(')
    derived = expression(color, 'auto const derived =', ');')
    (OUT / (label + 'DerivedAlpha.inc')).write_text(derived + '\n', encoding='utf-8')

# Current proxy alpha is no longer a standalone `alpha` variable: it is the
# alpha channel of the tint produced by applyLiquidProjectionOpacity. Extract
# that statement verbatim so the test exercises the real production expression.
current_proxy = extract(current, 'void buildLiquidProxySectionMesh(')
current_tint = expression(current_proxy, 'auto const tint =', ');')
(OUT / 'CurrentProxyTint.inc').write_text(current_tint + '\n', encoding='utf-8')
base_proxy = extract(base, 'void buildLiquidProxySectionMesh(')
base_alpha = expression(base_proxy, 'auto const alpha =', '));')
(OUT / 'BaselineProxyAlpha.inc').write_text(base_alpha + '\n', encoding='utf-8')

# Whole proxy owners, compared quad-for-quad by the test.
(OUT / 'CurrentProxyBody.inc').write_text(current_proxy + '\n', encoding='utf-8')
(OUT / 'BaselineProxyBody.inc').write_text(base_proxy + '\n', encoding='utf-8')
(OUT / 'ProxyColorEmitter.inc').write_text(
    extract(current, 'void setColorAbgr(') + '\n', encoding='utf-8')


def liquid_order(source):
    body = extract(source, 'void submitProjectionMeshPass(')
    markers = [
        ('prime', 'ActorShaderManager::setupShaderParameters('),
        ('exact', 'submitPraxisExactReplayImmediately('),
        ('retained', 'mesh->renderMesh('),
        ('normal', 'auto renderMeshes = '),
    ]
    found = []
    for name, marker in markers:
        start = 0
        while (pos := body.find(marker, start)) >= 0:
            found.append((pos, name))
            start = pos + len(marker)
    return [name for _, name in sorted(found)]


before = base_source(renderer)
now = (ROOT / renderer).read_text(encoding='utf-8-sig')
baseline_order = liquid_order(before)
current_order = liquid_order(now)
assert baseline_order == ['exact', 'retained', 'prime', 'normal'], baseline_order
# Two liquid families (native Exact Replay and merged glass/liquid) are primed
# before the normal-mesh guard, which is itself primed once more.
assert current_order == ['prime', 'exact', 'retained', 'prime', 'prime', 'normal', 'retained'], current_order
(OUT / 'LightingSubmissionOrder.inc').write_text(
    'inline constexpr std::array<const char*,4> baselineLightingOrder{'
    + ','.join('"%s"' % name for name in baseline_order) + '};\n'
    'inline constexpr std::array<const char*,7> currentLightingOrder{'
    + ','.join('"%s"' % name for name in current_order) + '};\n',
    encoding='utf-8',
)

# Preserve the original pre-normal guard byte for byte. Require every additional
# liquid-only guard to use precisely the same SDK statement and MAX arguments.
original = extract(before, 'if (auto* player = client.getLocalPlayer())')
normal_now = now[now.index('    // The ItemInHand/Entity materials'):]
assert extract(normal_now, 'if (auto* player = client.getLocalPlayer())') == original
liquid_now = now[now.index('        if (!nativeLiquidSections.empty())'):
                 now.index('            auto const signText = render::resolveSignTextMaterial(blendMaterial);')]
assert [line.strip() for line in extract(liquid_now, 'if (auto* player = client.getLocalPlayer())').splitlines()] \
    == [line.strip() for line in original.splitlines()]
merged_now = now[now.index('    if (renderAlphaLayer) {'):now.index('    // The ItemInHand/Entity materials')]
# The merged glass/liquid family uses the same call written compactly. Require
# the identical token stream (same function, same arguments, same order) rather
# than the same line breaks.
compact = lambda text: ''.join(text.split())
assert compact(extract(merged_now, 'if (auto* player=client.getLocalPlayer())')) \
    == compact(original), 'merged liquid guard must issue the identical SDK call'
assert now.count('ActorShaderManager::setupShaderParameters(') == 3
assert before.count('ActorShaderManager::setupShaderParameters(') == 1

world = (ROOT / 'src/projection/world/ProjectionVirtualWorld.cpp').read_text(encoding='utf-8-sig')
header = (ROOT / 'src/projection/world/ProjectionVirtualWorld.h').read_text(encoding='utf-8-sig')
scope = extract(header, 'class ScopedRegionWriteSuppression') + ';\n'
scope += 'thread_local bool gSuppressRegionWrites{};\n'
for signature in [
    'ScopedRegionWriteSuppression::ScopedRegionWriteSuppression()',
    'ScopedRegionWriteSuppression::~ScopedRegionWriteSuppression()',
    'bool regionWritesSuppressed()',
]:
    scope += extract(world, signature) + '\n'
(OUT / 'RegionWriteScope.inc').write_text(scope, encoding='utf-8')

# pairProjectedChests: the write scope must be the first statement, and the
# only other change from the pinned baseline is the consolidated world lookup.
current_chest = extract((ROOT / placement).read_text(encoding='utf-8-sig'), 'void pairProjectedChests(')
base_chest = extract(base_source(placement), 'void pairProjectedChests(')
assert current_chest.startswith(
    'void pairProjectedChests(BlockSource& region, ProjectionState& state) {\n'
    '    ScopedRegionWriteSuppression projectedWrites;\n'
), current_chest[:160]
normalized_chest = current_chest.replace('    ScopedRegionWriteSuppression projectedWrites;\n', '', 1)
normalized_chest = normalized_chest.replace(
    '        *state.worldLookup,\n',
    '        *state.expectedWorldBlocks,\n        *state.expectedWorldLiquids,\n',
    1,
)
assert normalized_chest == base_chest, 'pairProjectedChests changed beyond the documented scope'

# submitProjectedBlockActorPass: the native draw command must stay byte
# identical, the write scope must precede every native owner call, and the
# component gate must use the layer-aware predicate. Surrounding culling and
# timing are allowed to differ from the pinned baseline.
current_actor = extract(now, 'void submitProjectedBlockActorPass(')
base_actor = extract(before, 'void submitProjectedBlockActorPass(')
assert current_actor.count(NATIVE_ADMISSION) == 1
assert current_actor.index(NATIVE_ADMISSION) < current_actor.index('ScopedRegionWriteSuppression projectedWrites;')
assert current_actor.count('ScopedRegionWriteSuppression projectedWrites;') == 1
assert current_actor.index('ScopedRegionWriteSuppression projectedWrites;') < current_actor.index('ScopedTessellationBlocks')
assert current_actor.index('ScopedRegionWriteSuppression projectedWrites;') < current_actor.index('dispatcher.render(')
assert balanced_call(current_actor, 'dispatcher.render(') == balanced_call(base_actor, 'dispatcher.render(')
assert 'buildBodyShouldRender(projected.structureIndex)' in current_actor
assert 'correctionState == CorrectionState::Correct' not in current_actor
assert '*state.worldLookup,' in current_actor
assert '*state.expectedWorldBlockActors' in current_actor

record = {
    'base': BASE,
    'generated': {
        path.name: hashlib.sha256(path.read_bytes()).hexdigest()
        for path in sorted(OUT.glob('*.inc'))
    },
    'native_GPU': 'NOT_RUN',
    'scope': (
        'Verbatim production color expressions, whole proxy owners, lighting '
        'order, write scope and native draw command; CPU commands only, no '
        'engine ownership proof'
    ),
    'baseline_proxy': 'pinned commit ' + BASE,
    'opacity_stage_note': (
        'the historical intermediate proxy body commit is absent from this '
        'object store; the test compares the pinned baseline body directly '
        'against the current body instead'
    ),
}
(OUT / 'FIXTURE_SOURCE.json').write_text(json.dumps(record, indent=2) + '\n', encoding='utf-8')
print('Verbatim render-contract fixtures generated')
