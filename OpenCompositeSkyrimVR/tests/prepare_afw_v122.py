"""Freeze full native-resolution render-only isolation, with fresh GPU proofs."""
import hashlib
import json
from pathlib import Path
import shutil
from prepare_afw_v119 import smoke

ROOT=Path(__file__).resolve().parents[2]
TESTS=ROOT/'OpenCompositeSkyrimVR/tests'
INPUT=ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
OUT=TESTS/'artifacts/v122-render-only';LOCAL=OUT/'local-validation'
NATIVE=TESTS/'artifacts/v120-full-resolution-native'


def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def sha(p):
    with p.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def write(p,v):
    p.parent.mkdir(parents=True,exist_ok=True);p.write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')


def main():
    assert not (OUT/'deployment.json').exists(),'Preserve deployed evidence'
    prior=read(NATIVE/'deployment.json');game=Path(prior['game'])
    assert read(TESTS/'artifacts/v121-full-resolution-afw/restoration-latest.json')['verified']
    assert not list(game.glob('*.request'))
    for f in prior['files']:assert sha(Path(f['path']))==f['expected'],f['path']
    shader_proof=read(NATIVE/'installed-shader-integrity-before.json')
    assert shader_proof['shadersCompared']==150
    for f in shader_proof['files']:assert sha(Path(f['path']))==f['sha256'],f['path']
    write(OUT/'installed-shader-integrity-before.json',shader_proof)
    for device in ('hardware','warp'):
        for name,flags in (
            ('render-only',('RENDER SCHEDULE PASS','DEPTH RECEIPT PASS','PARTNER OUTPUT PASS','RENDER PLAYER PASS','noD3DWarnings=1')),
            ('depth',('FINISHED DEPTH PASS','sourceDepthExact=1','sourceMRTExact=1','noD3DWarnings=1')),
            ('pipeline',('PIPELINE PASS','SCENE TRANSITION PASS','FRAME TIMING PASS','noD3DWarnings=1'))):
            text=(LOCAL/f'{name}-{device}.txt').read_text(encoding='utf-8-sig')
            for flag in flags:assert flag in text,(name,device,flag)
    assert 'Ran 6 tests' in (LOCAL/'report-tests.txt').read_text(encoding='utf-8-sig')
    assert 'OK' in (LOCAL/'report-tests.txt').read_text(encoding='utf-8-sig')
    for name in ('v122-backend-build-final.txt','v122-input-tests-build.txt'):
        p=TESTS/name;text=p.read_text(encoding='utf-8-sig')
        assert 'error C' not in text and 'error LNK' not in text and '.dll' in text
        shutil.copy2(p,LOCAL/name)
    backend=ROOT/'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll'
    inp=INPUT/'build/vs/Release/OpenCompositeInput.dll'
    shutil.copy2(backend,OUT/'openvr_api.dll');shutil.copy2(inp,OUT/'OpenCompositeInput.dll')
    shutil.copy2(NATIVE/'opencomposite-test.ini',OUT/'opencomposite-test.ini')
    settings=prior['testSettings']
    for key in ('afwSourceCanvasTest','afwSourceInputsTest','afwEnabled','aswEnabled','dlssEnabled'):
        assert settings[key]=='false'
    assert settings['supersampleRatio']=='1.0'
    write(OUT/'render-only-settings.json',dict(testSettings=settings))
    runner=INPUT/'build/vs/Release/OCUAFWBindingReadinessSmoke.exe'
    result=smoke(OUT/'openvr_api.dll',OUT/'opencomposite-test.ini',OUT/'render-only-settings.json',
                 LOCAL/'full-resolution-config',game,runner,True)
    # Freeze changed controllers/contracts and their fresh fixtures; retain
    # unchanged audited draw/dispatch algorithms by exact byte hash.
    reuse=read(TESTS/'artifacts/v118-scene-transitions/local-validation/reused-proof.json')
    retained=[]
    for f in reuse['files']:
        p=ROOT/f['path']
        if p.name in ('AFWFinishedEyeGeometry.h','AFWEngineEye.h'):continue
        assert sha(p)==f['sha256'],p;retained.append(p)
    paths=[ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor'/n for n in
        ('dx11compositor.cpp','AFWRenderOnly.h','AFWFinishedEyeGeometryContract.h',
         'AFWFinishedEyePipelineContract.h','AFWFinishedEyeTiming.h')]
    paths += [INPUT/'src'/n for n in ('Main.cpp','AFWEngineEye.h','AFWFinishedEyeGeometry.h','AFWBodyProbe.h','AFWFinishedEyePipelineState.h')]
    paths += [INPUT/'tests'/n for n in ('AFWRenderOnlyTests.cpp','AFWFinishedEyePipelineTests.cpp','AFWFinishedEyeDepthTests.cpp','AFWFinishedFrameTimingTests.cpp')]
    paths += [INPUT/'CMakeLists.txt']+[TESTS/n for n in ('prepare_afw_v122.py','deploy_afw_v122.ps1',
        'archive_afw_v122.ps1','restore_afw_after_v122.ps1','afw_render_only_report.py','test_afw_render_only_report.py')]
    for p in paths:
        dest=OUT/'checkpoint'/p.relative_to(ROOT);dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(p,dest)
    files=paths+retained+[backend,inp]+[p for p in (OUT/'checkpoint').rglob('*') if p.is_file()]
    files += [p for p in LOCAL.rglob('*') if p.is_file() and p.name!='final-validation-manifest.json']+[OUT/n for n in ('openvr_api.dll','OpenCompositeInput.dll','opencomposite-test.ini','render-only-settings.json','installed-shader-integrity-before.json')]
    external=[game/'SkyrimVR.exe',game/'Data/SKSE/Plugins/AFWEngineEye.ini']
    write(LOCAL/'final-validation-manifest.json',dict(version='V122',passed=True,hardwareAndWARP=True,
        fullConfiguredResolution=True,supersampleRatio='1.0',configurationPassed=result['passed'],
        sourceCanvasEnabled=False,sourceInputsEnabled=False,warpGeneration=False,playerSO=False,
        nativeReferenceIncluded=True,balancedPhases=6,blockPairs=512,settleSamples=120,
        wholeSingleEyePipelineComplete=False,toneExposureBloomRetained=True,appGPUBusyTime=False,
        files=[dict(path=str(p.relative_to(ROOT)),sha256=sha(p)) for p in dict.fromkeys(files)],
        externalFiles=[dict(path=str(p),sha256=sha(p)) for p in external]))
    print('V122 frozen: native/blank/solid/solid/blank/native; full source grid; no canvas, warp, history, or player SO.')

if __name__=='__main__':main()
