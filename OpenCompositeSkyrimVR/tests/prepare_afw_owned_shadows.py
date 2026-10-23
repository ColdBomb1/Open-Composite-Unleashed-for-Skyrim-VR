"""Prepare exact captured shadow programs and their CPU dispatch witnesses."""
import json
import struct
from pathlib import Path
from prepare_afw_owned_targets import BASE, CAPTURE
from prepare_afw_compact_pipeline import REPLAY, CATALOG
from verify_afw_compact_boundaries import ROOT, sha

def prepare():
    previous = json.loads((ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v145-pipeline-domain/camera-job.json').read_text())
    manifest = json.loads((ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v146-native-execution/known-programs.json').read_text())
    codes = ['6658c36c82084d4f71fceb511c83718a5f7e561bd39d00782b32d0e555156c37',
             '8d527df994bb4ad217ab44a5ed54c9a8219f7c6056853ca6e6b4773502df6d1e']
    recipes = [r for line in CATALOG.read_text().splitlines() if
        (r := json.loads(line)).get('event') == 'shader_recipe' and
        r['recipe']['path'] == 'ScreenSpaceShadows/RaymarchCS.hlsl']
    rows = [json.loads(line) for line in CAPTURE.read_text().splitlines()]
    states = {r['id']:r for r in rows if r['event']=='state'}
    cases = []
    for command in (r for r in rows if r['event']=='command'):
        code = (states[command['state']].get('cs') or {}).get('sha256')
        if code not in codes:
            continue
        cb = next(s for s in command['constantSamples'] if s['stage']=='cs' and s['slot']==1)
        assert cb['firstConstant']==0 and cb['constantCount']==4096 and cb['cpuContents']['available']
        cpu = cb['cpuContents']; path = CAPTURE.parent/'cpu-constants'/(cpu['sha256']+'.bin')
        assert sha(path)==cpu['sha256'] and len(path.read_bytes())==128
        data=path.read_bytes()
        assert struct.unpack_from('2I',data,48)==(76,3)
        assert struct.unpack_from('If',data,112)==(1,44.)
        cases.append(dict(frame=command['frame'],phase=command['phase'],order=command['order'],
            providerEye=codes.index(code), groups=command['groups'], cpuPath=str(path),cpuSHA256=cpu['sha256'],
            producerViewport=[3647,3647]))
    assert len(cases)==14
    requests=[]
    for r in recipes:
        recipe=r['recipe']; eye=int(any(m['name']=='RIGHT' for m in recipe['macros']))
        for macro in recipe['macros']:
            if macro['name']=='SAMPLE_COUNT':macro['value']='76'
        requests.append(dict(ordinal=eye,recipe=recipe,origin='source_recipe_with_capture_verified_sample_count',
            nativeSHA256=codes[eye],nativeBytecodeFile=manifest['bytecodeFiles'][codes[eye]]))
    previous.update(requests=requests,bytecodeOutput=str(BASE/'shadow-bytecode'))
    (BASE/'shadow-camera-job.json').write_text(json.dumps(previous,indent=2)+'\n')
    job=dict(capture=str(CAPTURE),captureSHA256=sha(CAPTURE),cases=cases,
        nativeSource=str(REPLAY/'camera-sources/native'),overlaySource=str(REPLAY/'camera-sources/overlay'),
        nativePrograms=requests,compiledSamples=76,wholePipelineReady=False,performanceMeasured=False)
    (BASE/'shadow-dispatch-job.json').write_text(json.dumps(job,indent=2)+'\n')
    print(f'Prepared {len(cases)} captured dispatches and {len(requests)} exact native programs')

if __name__=='__main__':prepare()
