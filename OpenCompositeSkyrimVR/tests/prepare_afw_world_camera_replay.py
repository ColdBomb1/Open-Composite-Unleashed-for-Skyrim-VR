"""Prepare camera variants for actual observed stereo vertex programs, offline."""
import json
from pathlib import Path
from qualify_afw_world_camera_domains import qualify
from verify_afw_compact_boundaries import ROOT, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v140-world-camera-domains'
REPLAY = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v133-native-replay/20261002-193813-594996'
CATALOG = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v132-native-catalog/20261002-175833-526307/runtime/catalog-110604-1790982775685.jsonl'


def prepare():
    analysis = json.loads((BASE/'world-camera-analysis.json').read_text(encoding='utf-8'))
    assert analysis == json.loads(json.dumps(qualify(Path(analysis['capture']))))
    assert sha(CATALOG) == '9d349c48bd3d8534e77068db277c1789687e0083639f6dc4b31d15b3a63d86bf'
    records = {}
    for line in CATALOG.read_text(encoding='utf-8').splitlines():
        row = json.loads(line)
        if row['event'] == 'shader_recipe':
            records[row['ordinal']] = row
    job = json.loads((REPLAY/'camera-job.json').read_text(encoding='utf-8'))
    requests = []
    for program in analysis['stereoVertexPrograms']:
        ordinal = program['catalog'][0]['ordinal']
        row = records[ordinal]
        path = (CATALOG.parent/row['bytecodeFile']).resolve()
        assert row['nativeSHA256'] == program['sha256'] == sha(path)
        assert row['recipe']['profile'] == 'vs_5_0' and any(m['name'] == 'VR' for m in row['recipe']['macros'])
        requests.append(dict(ordinal=ordinal, recipe=row['recipe'], origin=row['origin'],
            nativeSHA256=row['nativeSHA256'], nativeBytecodeFile=str(path)))
    assert len(requests) == 46
    job.update(requests=requests, bytecodeOutput=str(BASE/'camera-bytecode'))
    (BASE/'camera-job.json').write_text(json.dumps(job, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(dict(prepared=True, observedNativePrograms=len(requests), expectedCameraVariants=2*len(requests),
        wholePipelineReady=False, deployed=False)))


if __name__ == '__main__':
    prepare()
