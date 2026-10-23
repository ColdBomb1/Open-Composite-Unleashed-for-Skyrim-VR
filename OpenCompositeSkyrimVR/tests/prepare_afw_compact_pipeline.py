"""Prepare all observed source-backed VR stages, not just scene vertex shaders.

Uses closed world/menu frames from existing captures. Unknown engine programs
remain explicit and are not implicitly authorized to run on compact images.
Every distinct captured recipe for an identical native code is replayed so a
code identity cannot silently choose a conflicting compact interpretation.
"""
from collections import Counter, defaultdict
import json
from pathlib import Path

from prepare_afw_world_camera_replay import REPLAY, CATALOG
from verify_afw_compact_boundaries import ROOT, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v145-pipeline-domain'
CAPTURES = [
    ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v139-native-execution/runtime/135812-1697677093/execution.jsonl',
    ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v143-native-execution/runtime/93412-1707103562/execution.jsonl',
]


def prepare():
    assert sha(CATALOG) == '9d349c48bd3d8534e77068db277c1789687e0083639f6dc4b31d15b3a63d86bf'
    codes, uses, captures = {}, defaultdict(Counter), []
    for capture in CAPTURES:
        rows = [json.loads(line) for line in capture.read_text(encoding='utf-8').splitlines()]
        states = {r['id']: r for r in rows if r['event'] == 'state'}
        shaders = {r['sha256']: r for r in rows if r['event'] == 'shader'}
        ends = {(r['phase'], r['frame']): r for r in rows if r['event'] == 'frame_end'}
        begins = {(r['phase'], r['frame']) for r in rows if r['event'] == 'frame_begin'}
        count = Counter((r['phase'], r['frame']) for r in rows if r['event'] == 'command')
        operations = Counter((r['phase'], r['frame']) for r in rows if r['event'] == 'resource_operation')
        for key, end in ends.items():
            assert key in begins and end['commands'] == count[key] and end['resourceOperations'] == operations[key]
        for command in rows:
            if command['event'] != 'command' or (command['phase'], command['frame']) not in ends or command['phase'] not in (3, 4):
                continue
            state = states[command['state']]
            for stage in ('vs', 'ps', 'cs', 'gs', 'hs', 'ds'):
                bound = state.get(stage)
                if not isinstance(bound, dict) or 'sha256' not in bound:
                    continue
                code = bound['sha256']
                metadata = shaders[code]
                if code in codes:
                    assert codes[code]['stage'] == metadata['stage']
                else:
                    codes[code] = metadata
                uses[code]['world' if command['phase'] == 3 else 'menu'] += 1
        captures.append(dict(path=str(capture), sha256=sha(capture), summary=rows[-1],
                             closedWorldFrames=sorted(f for phase, f in ends if phase == 3),
                             closedMenuFrames=sorted(f for phase, f in ends if phase == 4),
                             excludedOpenFrameCommands=sum(v for k, v in count.items() if k not in ends)))
    recipes = defaultdict(dict)
    for line in CATALOG.read_text(encoding='utf-8').splitlines():
        row = json.loads(line)
        if row['event'] == 'shader_recipe' and row['nativeSHA256'] in codes:
            key = json.dumps(row['recipe'], sort_keys=True)
            recipes[row['nativeSHA256']].setdefault(key, row)
    requests, inventory = [], []
    for code, metadata in sorted(codes.items()):
        selected = []
        for key, row in sorted(recipes[code].items()):
            if row['recipe']['profile'] not in ('vs_5_0', 'ps_5_0', 'cs_5_0'):
                continue
            if not any(m['name'] == 'VR' for m in row['recipe']['macros']):
                continue  # Camera-independent recipes retain their native program.
            path = (CATALOG.parent / row['bytecodeFile']).resolve()
            assert sha(path) == code
            selected.append(row['ordinal'])
            requests.append(dict(ordinal=row['ordinal'], recipe=row['recipe'], origin=row['origin'],
                                 nativeSHA256=code, nativeBytecodeFile=str(path)))
        inventory.append(dict(sha256=code, stage=metadata['stage'], uses=dict(uses[code]),
            catalog=metadata.get('catalog'), candidateRecipes=selected,
            route='prepare_camera_variants' if selected else 'native_contract_required',
            compactOwnershipQualified=False))
    job = json.loads((REPLAY / 'camera-job.json').read_text(encoding='utf-8'))
    job.update(requests=requests, bytecodeOutput=str(BASE / 'camera-bytecode'))
    BASE.mkdir(exist_ok=True)
    (BASE / 'camera-job.json').write_text(json.dumps(job, indent=2) + '\n', encoding='utf-8')
    report = dict(captures=captures, programs=inventory, programsByStage=dict(Counter(r['stage'] for r in inventory)),
                  sourceBackedCameraPrograms=sum(bool(r['candidateRecipes']) for r in inventory),
                  recipeRequests=len(requests), originalPrograms=len(inventory),
                  wholePipelineReady=False, performanceMeasured=False, gameLaunched=False)
    (BASE / 'pipeline-inventory.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: report[k] for k in ('originalPrograms', 'programsByStage', 'sourceBackedCameraPrograms', 'recipeRequests')}))


if __name__ == '__main__':
    prepare()
