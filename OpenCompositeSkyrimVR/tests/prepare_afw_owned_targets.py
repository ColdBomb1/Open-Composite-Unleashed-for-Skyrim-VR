"""Join native creation provenance and V146 target identities for compact ownership.

This is an explicit proposed creation plan. It does not authorize live compact
creation or classify arbitrary equal-size provider images as scene outputs.
"""
from collections import Counter, defaultdict
import json
from pathlib import Path

from afw_native_targets import analyze
from afw_execution_records import command_state
from verify_afw_compact_boundaries import ROOT, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v147-owned-pipeline'
CAPTURE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v146-native-execution/runtime/109316-1711877468/execution.jsonl'
CREATION = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v125-single-eye-domain/offline-target-replay/target-dimensions.json'
BANK = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v145-pipeline-domain/pipeline-job.json'


def prepare():
    rows = [json.loads(line) for line in CAPTURE.read_text(encoding='utf-8').splitlines()]
    assert rows[-1]['reason'] == 'complete' and not rows[-1]['failed']
    ownership = analyze(rows)
    assert ownership['excludedOpenFrameCommands'] == 0 and len(ownership['closedFrames']) == 4
    resources = {r['id']: r for r in rows if r['event'] == 'resource'}
    states = {r['id']: r for r in rows if r['event'] == 'state'}
    witnesses = [r for r in rows if r['event'] == 'native_targets']
    assert all(r['generation'] == 1 and r['slots'] == witnesses[0]['slots'] for r in witnesses)
    slots = witnesses[0]['slots']
    keyed = {(s['kind'], s['target']): s for s in slots}
    root, depth = keyed[0, 1]['resource'], keyed[1, 0]['resource']
    assert (resources[root]['width'], resources[root]['height']) == (7294, 3647)
    camera = {r['nativeSHA256'] for r in json.loads(BANK.read_text())['programs']}
    co_outputs = defaultdict(list)
    for command in (r for r in rows if r['event'] == 'command'):
        state = command_state(states, command)
        output = {v['resource'] for v in state.get('outputs', []) if v}
        if root not in output or (state.get('depth') or {}).get('resource') != depth:
            continue
        if any((state.get(s) or {}).get('sha256') not in camera for s in ('vs', 'ps')):
            continue
        if command['kind'] not in (2, 3) or command['instances'] < 2 or command['instances'] % 2:
            continue
        for resource in output:
            co_outputs[resource].append(dict(frame=command['frame'], phase=command['phase'], order=command['order'],
                vertex=state['vs']['sha256'], pixel=state['ps']['sha256']))
    creation = json.loads(CREATION.read_text())
    native = {(r['kind'], r['id']): r for r in creation['native']['targets']}
    compact = {(r['kind'], r['id']): r for r in creation['proposedCompact']['targets']}
    rules, unresolved = [], []
    for slot in slots:
        key = slot['kind'], slot['target']
        desc = resources[slot['resource']]
        n, c = native.get(key), compact.get(key)
        evidence, proposed, storage = {}, None, None
        if n and (n['width'], n['height']) != (c['width'], c['height']):
            assert (desc['width'], desc['height']) == (n['width'], n['height']), key
            proposed, storage = [c['width'], c['height']], 1
            evidence = dict(kind='reviewed_native_width_producer', callRVA=n['callRVA'],
                externalShim=n['externalShim'], nativeCaller=[n['width'], n['height']])
        elif n:
            proposed, storage = [desc['width'], desc['height']], 2
            evidence = dict(kind='native_producer_independent_of_scene_width', callRVA=n['callRVA'],
                externalShim=n['externalShim'], nativeCaller=[n['width'], n['height']],
                actualExtentMatchesHistoricalModel=proposed == [n['width'], n['height']])
        elif slot['resource'] in co_outputs:
            assert (desc['width'], desc['height'], desc['arraySize'], desc['samples']) == (7294, 3647, 1, 1)
            proposed, storage = [3647, 3647], 1
            evidence = dict(kind='prepared_scene_MRT_co_output', examples=co_outputs[slot['resource']][:2],
                observedCommands=len(co_outputs[slot['resource']]),
                providerCreationNotYetQualified=True)
        elif key == (1, 6):
            # Native cubemap depth has its own cube allocator, outside the 2D
            # scene-width producer. Its current descriptor is kept verbatim.
            proposed, storage = [desc['width'], desc['height']], 2
            evidence = dict(kind='independent_native_cubemap_depth', nativeCubeCalls=creation['native']['skipped'])
        else:
            unresolved.append(dict(slot=slot, descriptor=desc))
            continue
        full_chain = bool(n and n.get('mipLevel') == -1 and desc['mips'] > 1)
        if full_chain:
            assert desc['mips'] == max(desc['width'], desc['height']).bit_length()
        rules.append(dict(kind=key[0], target=key[1], resource=slot['resource'], storage=storage,
            native=desc, compactExtent=proposed, fullMipChain=full_chain,
            compactMips=max(proposed).bit_length() if full_chain else desc['mips'], evidence=evidence))
    domains = {r['resource']: r['storage'] for r in rules}
    graph = []
    for p in ownership['issuedPasses']:
        graph.append(dict(p, outputDomains=[dict(resource=r, storage=domains.get(r)) for r in p['boundOutputs']]))
    report = dict(schema=1, capture=str(CAPTURE), captureSHA256=sha(CAPTURE),
        creationEvidence=str(CREATION), creationSHA256=sha(CREATION), cameraBank=str(BANK), cameraBankSHA256=sha(BANK),
        ownership=ownership, rules=rules, unresolvedNativeSlots=unresolved, issuedPasses=graph,
        nativeTargetCount=len(slots), targetClasses=dict(Counter(r['storage'] for r in rules)),
        coOutputTargets=[r['target'] for r in rules if r['evidence']['kind']=='prepared_scene_MRT_co_output'],
        unregisteredProviderOutputs=ownership['unregisteredOutputBindings'],
        wholePipelineReady=False, providerCreationQualified=False, performanceMeasured=False)
    BASE.mkdir(exist_ok=True)
    (BASE/'owned-targets.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps({k:report[k] for k in ('nativeTargetCount','targetClasses','coOutputTargets','unresolvedNativeSlots','wholePipelineReady')}))
    return report


if __name__ == '__main__':
    prepare()
