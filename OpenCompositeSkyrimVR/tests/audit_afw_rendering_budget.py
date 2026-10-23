"""Reconcile user GPU numbers with archived paired issued-draw evidence.

Read-only analysis; the archived session is not the user's high-resolution run.
"""
import hashlib
import json
from pathlib import Path

tests = Path(__file__).resolve().parent
source = tests / 'artifacts/v92-live-world-snapshot-20260928-043439'
out = tests / 'artifacts/v93-high-resolution-budget-20260928'
out.mkdir(exist_ok=True)
draws = json.loads((source/'draw-costs.json').read_text())
analysis = json.loads((source/'analysis.json').read_text())
passes = json.loads((source/'render-passes.json').read_text())
assert draws['validAttribution'] and passes['validAttribution']

def draw(mode, identity):
    rows = [row for row in draws['modes'][mode] if row['id'] == identity]
    assert len(rows) == 1
    return rows[0], draws['draws'][str(identity)]

paired = []
for native_id, afw_id in ((32,124),(64,155),(35,127)):
    native, ni = draw('native',native_id)
    afw, ai = draw('shared',afw_id)
    # Exact observed binding identity across draw types. Do not invent shader names.
    assert all(ni[key] == ai[key] for key in ('vs','ps','gs','rt','ds'))
    assert ni['kind'] == 2 and ai['kind'] == 0 and not ni['indirect'] and not ai['indirect']
    assert ni['instances'] == ni['observed']*2 and ai['instances'] == ai['observed']
    paired.append(dict(nativeId=native_id, afwId=afw_id,
        bindingIdentity={key:ni[key] for key in ('vs','ps','gs','rt','ds')},
        nativeInstancesPerDraw=2, afwInstancesPerDraw=1,
        nativeDiagnosticMs=native['exclusiveMs']['mean'],
        afwDiagnosticMs=afw['exclusiveMs']['mean'],
        nativeCalls=native['calls']['mean'], afwCalls=afw['calls']['mean']))

quads = []
for identity in (101,70):
    native, ni = draw('native',identity)
    afw, ai = draw('shared',identity)
    assert ni == ai and ni['elements'] == 6*ni['observed'] and ni['kind'] == 0
    target = draws['objects'][str(ni['rt'])]
    quads.append(dict(id=identity, elementsPerDraw=6, shaderNames='unknown',
        targetWidth=int(target['width']),targetHeight=int(target['height']),
        nativeDiagnosticMs=native['exclusiveMs']['mean'],
        afwDiagnosticMs=afw['exclusiveMs']['mean']))

native = analysis['modes']['native']
afw = analysis['modes']['shared']
gross = native['gpuRenderMs'] - afw['gpuRenderMs']
extra = afw['gpuPrepMs'] - native['gpuPrepMs']
net = native['gpuTotalMs'] - afw['gpuTotalMs']
assert abs(gross-extra-net) < 1e-9
base_ms, afw_ms = 19.2,16.6
budget = dict(
    reported=dict(resolutionPerEye=[3560,3560],dlss=False,nativeGpuMs=base_ms,
        afwGpuMs=afw_ms,nativeFps=50,afwFps=56,logsForThisRunAvailable=False,
        savedGpuMs=base_ms-afw_ms,gpuTimeReductionPercent=100*(1-afw_ms/base_ms),
        gpuThroughputGainPercent=100*(base_ms/afw_ms-1),fpsGainPercent=100*(56/50-1)),
    targets=dict(throughputGain30Percent=dict(targetGpuMs=base_ms/1.3,
        additionalMsNeeded=afw_ms-base_ms/1.3),gpuTimeReduction30Percent=dict(
        targetGpuMs=base_ms*.7,additionalMsNeeded=afw_ms-base_ms*.7)),
    archivedV92=dict(native=native,afw=afw,grossRenderSavedMs=gross,
        extraPreparationMs=extra,netSavedMs=net,worldDrawPairs=paired,
        retainedFullSizeQuadDraws=quads),
    sourceHashes={name:hashlib.sha256((source/name).read_bytes()).hexdigest()
        for name in ('analysis.json','draw-costs.json','render-passes.json')},
    limits=['User high-resolution readings are not a settled paired capture.',
        'Current local logs still belong to the DLSS session; its failures cannot be assigned to the reported non-DLSS run.',
        'Archived diagnostic costs contain instrumentation overhead and are not removable budgets.',
        'Matched shader/resource identity and instance counts prove reduced issued work for these groups, not every game pass.',
        'Quad draw shader names are unknown; six elements and full-size targets alone do not prove their exact post-processing effect.',
        'No production/configuration/deployment changes and no new measured gain.'])
(out/'budget.json').write_text(json.dumps(budget,indent=2)+'\n')
print(json.dumps(dict(output=str(out),reported=budget['reported'],targets=budget['targets'],
    grossRenderSavedMs=gross,extraPreparationMs=extra,netSavedMs=net,worldDrawPairs=paired),indent=2))
