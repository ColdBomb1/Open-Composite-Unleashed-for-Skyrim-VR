"""Freeze post-run V125 analysis, verify restoration, and preserve the legacy handoff bytes."""
import hashlib
import json
from pathlib import Path
import re
from afw_target_domain_report import report

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'OpenCompositeSkyrimVR/tests'
BASE = TESTS / 'artifacts/v125-single-eye-domain'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    restored = json.loads((BASE / 'restoration-latest.json').read_text(encoding='utf-8-sig'))
    assert restored['verified'] and restored['exactPriorINI'] and restored['auditPluginRemoved']
    for item in restored['baselineFiles']:
        assert sha(Path(item['path'])) == item['expected'], item['path']
    run = Path(restored['run'])
    log = run / 'AFWTargetDomainAudit.log'
    parsed = report(log.read_text(encoding='utf-8-sig'))
    assert parsed['complete'] and parsed['observedCreationCalls'] == 228
    assert parsed['ownedDescriptorCount'] == 206 and parsed['aliasPropertiesCount'] == 22
    assert len(parsed['mainGenerations']) == 2 and parsed['rendererCount'] == 1
    assert [(x['message'], x['records']) for x in parsed['lifecycle']] == [(0, 0), (1, 0), (6, 114), (8, 228), (2, 228), (3, 228), (2, 228), (3, 228)]
    skse = Path('C:/Users/JLWel/Documents/GitHub/cs-pl-vr/extern/CommonLibSSE-NG/include/SKSE/Interfaces.h')
    enum = re.search(r'enum : std::uint32_t\s*\{\s*kPostLoad,.*?kTotal\s*\};', skse.read_text(), re.S).group()
    names = re.findall(r'\bk\w+', enum)
    assert names == ['kPostLoad', 'kPostPostLoad', 'kPreLoadGame', 'kPostLoadGame', 'kSaveGame', 'kDeleteGame', 'kInputLoaded', 'kNewGame', 'kDataLoaded', 'kTotal']
    post = run / 'post-run-validation'
    post.mkdir(exist_ok=True)
    sources = []
    for p in (Path(__file__), TESTS / 'afw_target_domain_report.py', TESTS / 'test_afw_target_domain_report.py'):
        dest = post / p.name
        dest.write_bytes(p.read_bytes())
        sources.append(dict(path=str(p.relative_to(ROOT)), sha256=sha(p), snapshot=dest.name))
    (post / 'skse-lifecycle-enum.txt').write_text(enum + '\n')
    resolved = run / 'target-domain-report-resolved.json'
    resolved.write_text(json.dumps(parsed, indent=2) + '\n')
    replay = BASE / 'offline-target-replay/verification.json'
    assert json.loads(replay.read_text())['verified']
    game = Path(restored['baselineFiles'][0]['path']).parent
    assert not (game / 'AFWTargetDomainAudit.request').exists()
    assert not (game / 'Data/SKSE/Plugins/AFWTargetDomainAudit.dll').exists()
    generation_rows = [{(r['kind'], r['id']): r for r in parsed['records'] if r['generation'] == g} for g in (1, 2)]
    size_changes = [dict(kind=k[0], id=k[1], before=[a['requestedWidth'], a['requestedHeight']],
                         after=[generation_rows[1][k]['requestedWidth'], generation_rows[1][k]['requestedHeight']])
                   for k, a in generation_rows[0].items() if
                   (a['requestedWidth'], a['requestedHeight']) != (generation_rows[1][k]['requestedWidth'], generation_rows[1][k]['requestedHeight'])]
    result = dict(complete=True, creationCalls=228, ownedTextureDescriptors=206, aliasProperties=22,
                  mainGenerations=parsed['mainGenerations'], lifecycle=parsed['lifecycle'],
                  saveLoadsReusedResources=True, generationDimensionChanges=size_changes,
                  sourceSnapshots=sources, logSHA256=sha(log), resolvedReportSHA256=sha(resolved),
                  lifecycleHeader=dict(path=str(skse), sha256=sha(skse)),
                  restoration=dict(verified=True, receiptSHA256=sha(BASE / 'restoration-latest.json')),
                  offlineCreationVerificationSHA256=sha(replay), compactDeployed=False,
                  runtimeCompactPipelineProven=False, performanceSavingsMeasured=False,
                  limits='Alias properties were checked against captured parent descriptors. Actual native alias '
                         'view descriptors were not captured. Offline GPU view fixtures are separate evidence. '
                         'This mapping run has no native/compact GPU-time comparison.')
    (post / 'verification.json').write_text(json.dumps(result, indent=2) + '\n')
    handoff = ROOT / 'OpenCompositeSkyrimVR/doc/AFW-HANDOFF-20260910.md'
    prefix = '''# Current state: V125 archived; native creation contract verified offline (2026-10-02)

V125 is complete and normal setup is restored. No diagnostic marker/plugin or
compact rendering candidate is installed. V93 backend, V88 Input (game/Vortex),
and exact prior INI were verified. Restoration time: 08:54:13 EDT.

Run: tests/artifacts/v125-single-eye-domain/run-20261002-085413-824
Resolved report: target-domain-report-resolved.json (complete).
Post-run evidence: post-run-validation/verification.json.
228 creation calls, 206 owned descriptors, 22 alias property records, one
renderer, two main allocation generations. Native world grid 7294x3647 means
3647x3647 per eye. Two PreLoadGame/PostLoadGame pairs both remained at 228 calls:
save reload reused resources. Independent save screenshot changed from 160x192
to 128x192 between startup generations; do not call the entire sets identical.
Aliases have views, no owned texture; parent+mip validation resolves the initial
observer report without another run. Actual native alias views remain uncaptured.

Implemented AFWCompactCreationDomain.h plus offline native x64 creation replay.
Creation must select one image slot BEFORE native downstream dimension/mip math.
Preserve physical per-eye grid and independent local map/screenshot widths. Books
derive size from height and need no width correction. Seven readiness domains
must qualify together; no native packed shader fallback against compact targets.
Native instruction replay matches 104 dimensions in EACH startup generation.
Ten excluded rows per generation are external CS/cube behavior and independent
screenshot preset globals, explicitly recorded. Modeled globals are not a live
global snapshot. Counterfactual compact producer changes 75 target sizes at this
grid; this is NOT a performance result or runtime readiness proof.

Offline evidence: tests/artifacts/v125-single-eye-domain/offline-target-replay
Both hardware/WARP passed: 1306 color property rows from seven native/compact
grids, 71 actual mip-view cases per device, opaque VR tails preserved, actual
SRV/RTV/UAV parent identity and pixel readback, no D3D warnings. 19 Python tests.
Existing deployed evidence/predeploy manifests were preserved.

Next: couple native creation with source-eye shader selection, camera/viewport,
CS allocations/dispatch, temporal/cross-eye ownership, per-eye UI and compact XR
submission. The contract is not connected to live rendering yet. No repeat
headset mapping test is needed; no new candidate is ready for a headset run.
Keep original per-eye resolution/FOV in timing comparisons. Prior V124 settled
native 19.865088ms vs blank 13.246464ms and solid 13.243904ms (~33.3% interval
reduction) is rendering-only, not final AFW GPU busy time or a proven savings cap.
Do not launch Skyrim through tools. Continue autonomously until a concrete live
test is ready. User prioritizes whole-pipeline one-eye rendering over pass pruning.

See doc/AFW-v125-compact-domain-foundation-20261002.md for details.

---

'''
    before = handoff.read_bytes()
    encoded = prefix.encode('ascii')
    if not before.startswith(encoded):
        handoff.write_bytes(encoded + before)
        assert handoff.read_bytes()[len(encoded):] == before
    print(json.dumps(dict(complete=True, restored=True, calls=228, owned=206, aliases=22,
                         generationDimensionChanges=size_changes, compactDeployed=False, performanceSavingsMeasured=False)))


if __name__ == '__main__':
    main()
