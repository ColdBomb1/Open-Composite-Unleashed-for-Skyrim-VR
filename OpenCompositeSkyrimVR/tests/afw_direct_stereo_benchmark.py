"""Direct native-atlas rendering and reconstruction benchmark. No historical suite.

The prototype removes qualified geometry and two native compute kernels in
place. Other postprocessing/shared work remains native. Queue elapsed times
are not GPU-busy measurements; compare CPU times and report the limitation.
"""
import argparse
from datetime import datetime
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import time

ROOT = Path(__file__).resolve().parents[2]
INPUT = ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
ARTIFACTS = ROOT/'OpenCompositeSkyrimVR/tests/artifacts'
VERSION = 333
BASE = ARTIFACTS/f'v{VERSION}-direct-render-benchmark'
PACK = ARTIFACTS/'direct-stereo-selectors-4/direct-programs.json'
GAME = Path('C:/SteamLibrary2/steamapps/common/SkyrimVR')
DLL = INPUT/'build/vs/Release/OpenCompositeInput.dll'
TARGETS = [GAME/'Data/SKSE/Plugins/OpenCompositeInput.dll',
           Path('C:/Users/JLWel/AppData/Roaming/Vortex/skyrimvr/mods/OpenCompositeInput/SKSE/Plugins/OpenCompositeInput.dll')]
INI = GAME/'opencomposite.ini'
MARKER = GAME/'AFWDirectStereo.request'
BENCHMARK_KEYS = ('afwEnabled', 'afwRenderSkip', 'afwNativeSceneDepth', 'afwNativeHands')


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def read(p):
    return json.loads(Path(p).read_text())


def write(p, value):
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(value, indent=2)+'\n')


def sources():
    # Hashing is cheap; running every historical image replay is not.
    files = list((INPUT/'src').glob('*.h')) + [INPUT/'src/Main.cpp', INPUT/'CMakeLists.txt']
    files += list((INPUT/'tests').glob('AFWDirectStereo*Tests.cpp')) + list((INPUT/'tests').glob('AFWDirectStereo*Fixture.h'))
    files += [Path(__file__).resolve(), Path(__file__).with_name('test_afw_direct_stereo_benchmark.py'), PACK]
    if VERSION >= 309:
        files += [Path(__file__).with_name('prepare_afw_direct_quality.py')]
        files += [ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye'/n for n in ('mesh.hlsl', 'gather.hlsl', 'water-detail.hlsl')]
    if VERSION >= 311:
        files += [Path(__file__).with_name('prepare_afw_direct_specialized.py'),
                  Path(__file__).with_name('AFWFinishedEyeWorldTests.cpp'),
                  Path(__file__).with_name('AFWFinishedEyeReplay.cpp'),
                  Path(__file__).with_name('AFWFinishedEyeVisibilityTests.h'),
                  INPUT/'tests/AFWFinishedWarpTests.cpp', INPUT/'tests/AFWFinishedCost.cpp']
        files += sorted((BASE/'world-test-programs').glob('*.cso'))
    if VERSION >= 312:
        files += [ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/ui-compose.hlsl']
    if VERSION >= 313:
        files += [Path(__file__).with_name('prepare_afw_direct_edges.py')]
        files += [ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye'/n for n in
                  ('world-edge-confidence.hlsl','player-geometry-composite.hlsl','world-background.hlsl',
                   'world-background-sample.hlsl','geometry-gap-repair.hlsl')]
    if VERSION >= 314:
        files += [Path(__file__).with_name('prepare_afw_direct_water_edges.py'), INPUT/'tests/AFWFinishedWaterTests.cpp', BASE/'water-tests.json']
    if VERSION >= 315:
        files += [Path(__file__).with_name('prepare_afw_direct_water_temporal.py'), Path(__file__).with_name('replay_afw_direct_water_temporal.py')]
    if VERSION >= 316:
        files += [Path(__file__).with_name('prepare_afw_paired_diagnostic.py'), Path(__file__).with_name('analyze_afw_paired_capture.py')]
    if VERSION >= 317:
        files += [Path(__file__).with_name('prepare_afw_static_appearance.py'), Path(__file__).with_name('replay_afw_paired_appearance.py')]
    if VERSION >= 318:
        files += [Path(__file__).with_name('prepare_afw_history_primary.py'), Path(__file__).with_name('assess_afw_history_primary.py')]
    if VERSION >= 319:
        files += [Path(__file__).with_name('prepare_afw_history_detail.py'), Path(__file__).with_name('assess_afw_history_filter.py')]
    if VERSION >= 320:
        files += [Path(__file__).with_name('prepare_afw_material_motion.py'),ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/material-motion.hlsl']
    if VERSION >= 321:
        files += [Path(__file__).with_name('review_afw_distant_water.py')]
    files += list((ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor').glob('AFW*.h'))
    files += list((ROOT/'OpenCompositeSkyrimVR/DrvOpenXR').glob('AFW*.h'))
    if VERSION >= 323:
        files += [Path(__file__).with_name('prepare_afw_source_diagnostic.py'),
                  Path(__file__).with_name('analyze_afw_source_evidence.py'),
                  Path(__file__).with_name('test_afw_source_evidence.py')]
    if VERSION >= 324:
        files += [Path(__file__).with_name('prepare_afw_native_water_history.py'),
                  ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/native-water-history.hlsli',
                  BASE/'native-water-history.hlsl', BASE/'native-water-programs.json']
    if VERSION == 327:
        files += [Path(__file__).with_name('prepare_afw_water_terms.py'),INPUT/'tests/AFWDirectWaterMaterialEvidenceFixture.h',
                  BASE/'water-terms-preparation.json']
        files += sorted((BASE/'water-terms-bytecode').glob('*.dxbc'))
    if VERSION >= 328:
        files += [Path(__file__).with_name('prepare_afw_planar_history.py'),Path(__file__).with_name('replay_afw_planar_history.py')]
        files += sorted((BASE/'plane-history').glob('*.dxbc')) + sorted((BASE/'plane-current').glob('*.dxbc'))
    if VERSION >= 329:
        files += [Path(__file__).with_name('prepare_afw_fused_resolve.py'),Path(__file__).with_name('replay_afw_fused_resolve.py')]
        files += [ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/water-detail.hlsl']
        for name in ('cached-history0','cached-history1','cached-current0','cached-current1','invariant-material','fused-resolve'):
            files += sorted((BASE/name).glob('*.dxbc'))
    if VERSION >= 330:
        files += [Path(__file__).with_name('prepare_afw_background_reduction.py'),
                  Path(__file__).with_name('replay_afw_background_reduction.py'), BASE/'background-tests.json']
        files += sorted((BASE/'background').glob('*.dxbc')) + sorted((BASE/'edgeBackground').glob('*.dxbc'))
    if VERSION >= 331:
        files += [Path(__file__).with_name('prepare_afw_cooperative_material.py'),
                  Path(__file__).with_name('replay_afw_cooperative_material.py'),
                  INPUT/'tests/AFWWorldStageCost.h',
                  ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/material-motion-cooperative.hlsl']
        files += sorted((BASE/'cooperative-material').glob('*.dxbc'))
    if VERSION >= 332:
        files += [Path(__file__).with_name('prepare_afw_reconstruction_batch.py'),
                  Path(__file__).with_name('replay_afw_reconstruction_batch.py')]
        files += sorted((BASE/'loop-history').glob('*.dxbc'))
        files += sorted((BASE/'loop-current').glob('*.dxbc'))
    if VERSION >= 333:
        files += [Path(__file__).with_name('prepare_afw_final_composition.py'),
                  Path(__file__).with_name('replay_afw_final_composition.py'),INPUT/'tests/AFWFinalCompositionCost.h']
        files += sorted((BASE/'final-composition').glob('*.dxbc'))
    if VERSION >= 308:
        manifest = BASE/'warp-programs.json'
        files += [manifest, *sorted((BASE/'programs').glob('*.dxbc'))]
    return {str(p): sha(p) for p in files}


def tests():
    before = sources()
    output = BASE/'validation'
    output.mkdir(parents=True, exist_ok=False)
    start = time.monotonic()
    commands = []

    def run(args, label):
        log = output/(label+'.txt')
        began = time.monotonic()
        with log.open('w') as stream:
            result = subprocess.run(list(map(str, args)), stdout=stream, stderr=subprocess.STDOUT)
        commands.append(dict(command=list(map(str, args)), seconds=time.monotonic()-began,
                             exitCode=result.returncode, log=str(log), sha256=sha(log)))
        result.check_returncode()

    targets = ['OpenCompositeInput', 'OCUAFWDirectStereoDrawTests', 'OCUAFWDirectStereoRuntimeTests']
    run(['python', ROOT/'OpenCompositeSkyrimVR/tests/test_afw_direct_stereo_benchmark.py'], 'collector')
    if VERSION >= 323:
        run(['python', ROOT/'OpenCompositeSkyrimVR/tests/test_afw_source_evidence.py'], 'source-formats')
    if VERSION >= 308:
        targets += ['OCUAFWDirectStereoWarpTests']
    if VERSION >= 311:
        targets += ['OCUAFWFinishedEyeWorldTests']
    if VERSION >= 314:
        targets += ['OCUAFWFinishedWaterTests']
    if VERSION >= 330:
        targets += ['OCUAFWFinishedCost']
    run(['cmake', '--build', INPUT/'build/vs', '--config', 'Release', '--target', *targets, '--parallel', '4'], 'build')
    reports = []
    for test in (('Draw', 'Runtime', 'Warp') if VERSION >= 308 else ('Draw', 'Runtime')):
        exe = INPUT/'build/vs/Release'/f'OCUAFWDirectStereo{test}Tests.exe'
        for device in ('hardware', 'warp'):
            report = output/f'{test.lower()}-{device}.json'
            args = [exe, device, *([PACK] if test == 'Runtime' else [BASE/'warp-programs.json'] if test == 'Warp' else []), report]
            run(args, report.stem)
            r = read(report)
            assert r['passed'] and r['debugWarnings'] == 0
            if test == 'Draw':
                assert r['cases'] == 48 and r['computeCases'] == 4
                assert r['nativeIAVertices'] == 2*r['selectedIAVertices']
                assert r['selectedPixelsExact'] and r['partnerUntouched'] and r['bindingStateRestored']
                assert r['postCases'] == 24 and r['postAdmissionCases'] >= 8
                assert r['postSelectedPixelsExact'] and r['postPartnerUntouched'] and r['postWorkReduced']
            elif test == 'Runtime':
                assert r['programsInstalled'] == 45 and r['runtimeReplacements'] == 18000
                assert len(r['runtimeAcceptedSamples']) == 4 and min(r['runtimeAcceptedSamples']) > 20
                assert r['menuPhaseCases'] == 8 and r['readinessCases'] == 6
                assert r['projectionCases'] == 408 and r['jitteredRuntimeCompleted']
                assert min(r['nestedSubmitAccepted']) > 10 and min(r['externalSubmitAccepted']) > 10
                assert r['missingMarkerRejected'] == 1
                if VERSION >= 311:
                    assert r['malformedWarpStagesRejected'] == 2
                if VERSION >= 323:
                    assert r['sourceEvidence']['passed'] and r['sourceEvidence']['frames'] == 24
                    assert r['sourceEvidence']['planesChecked'] == 576
                    if VERSION >= 326:
                        assert r['sourceEvidence']['offcenterDepthChecks'] == 4
                if VERSION == 327:
                    assert r['materialEvidence']['passed'] and r['materialEvidence']['nativeTarget0Exact']
                    assert r['materialEvidence']['bindingsRestored'] and r['materialEvidence']['eyesChecked']==2
                    run(['python', Path(__file__).with_name('analyze_afw_source_evidence.py'),
                         Path(r['sourceEvidence']['report']).parent], f'source-reader-{device}')
            else:
                assert r['pixelChecks'] >= 24 and r['nativeSourceUnchanged'] and r['bindingsRestored']
                assert r['sixPhaseSchedule'] and r['completed'] >= 12
                assert r['playerPixelChecks'] == 12 and min(r['runtimeAcceptedSamples']) > 40
                assert r['runtimeGeneratedFrames'] >= 720
                if VERSION >= 309:
                    assert r['stereoUIProducerPreserved'] and r['uiSnapshotSurvivesClear']
                    assert r['edgeResolveCases'] >= 30 and r['waterAdapterCases'] >= 8
                    assert r['waterFrames'] == 12
                if VERSION >= 310:
                    assert r['waterConsumerCases'] >= 12
                    assert r['runtimeWaterFrames'] == r['runtimeGeneratedFrames']
                    assert min(r['runtimeWaterReadyByEye']) >= 360
                if VERSION >= 311:
                    assert r['warpStageTimingsValidated'] and r['phaseSpecializedWorld']
                if VERSION >= 312:
                    assert r['directPackedComposition'] and r['compactSourceCases'] >= 2 and r['packedUICases'] >= 4
                if VERSION >= 313:
                    assert r['edgeConfidenceComposition'] and r['edgeCompositionCases'] >= 16
                if VERSION >= 314:
                    assert r['waterBeforeHistoryResolve']
                if VERSION >= 315:
                    assert r['waterSameEyeHistoryAvailableFrames'] >= 10
                if VERSION >= 324:
                    assert r['nativeWaterHistoryTest']['passed'] and r['nativeWaterHistoryTest']['maxError'] < .0002
                    assert r['nativeWaterHistory']['applied'] > 1000 and r['nativeWaterHistory']['rejected'] == 0
                if VERSION >= 331:
                    assert r['materialLayoutCases'] == 2 and r['cooperativeMaterial']
                if VERSION >= 333:
                    assert r['finalLayoutCases'] == 2 and r['finalPackedComposition']
                    assert r['finalIntermediateBytesAvoided'] > 0
            reports.append(dict(path=str(report), sha256=sha(report), binary=str(exe), binarySHA256=sha(exe)))
    if VERSION in (323, 324, 326, 327):
        exe = INPUT/'build/vs/Release/OCUAFWDirectStereoWarpTests.exe'
        for device in ('hardware', 'warp'):
            report = output/f'source-{device}.json'
            run([exe, device, BASE/'warp-programs.json', report, 'source-offcenter' if VERSION in (326,327) else 'source'], f'source-{device}')
            r = read(report)
            assert r['passed'] and r['debugWarnings'] == 0 and r['sourceEvidenceTest']
            assert r['sourceEvidence']['completed'] == (32 if VERSION in (326,327) else 24) and not r['sourceEvidence']['failure']
            assert r['waterDrawIssues'] == 5000
            if VERSION >= 324:
                assert r['nativeWaterHistory']['applied'] > 1000 and r['nativeWaterHistory']['rejected'] == 0
            run(['python', Path(__file__).with_name('analyze_afw_source_evidence.py'),
                 report.with_suffix('.fixture')/'source-evidence'], f'source-integrated-reader-{device}')
            reports.append(dict(path=str(report), sha256=sha(report), binary=str(exe), binarySHA256=sha(exe)))
    if VERSION in (316, 325):
        exe = INPUT/'build/vs/Release/OCUAFWDirectStereoWarpTests.exe'
        for device in ('hardware', 'warp'):
            report = output/f'paired-{device}.json'
            run([exe, device, BASE/'warp-programs.json', report, 'paired'], f'paired-{device}')
            r = read(report)
            assert r['passed'] and r['debugWarnings'] == 0 and r['pairedCaptureTest']
            assert r['pairedCaptures']['completed'] == 4 and r['pairedCaptures']['keyMask'] == 15
            run(['python', Path(__file__).with_name('analyze_afw_paired_capture.py'), report.with_suffix('.fixture')/'captures'], f'paired-analysis-{device}')
            reports.append(dict(path=str(report), sha256=sha(report), binary=str(exe), binarySHA256=sha(exe)))
    if VERSION >= 311:
        exe = INPUT/'build/vs/Release/OCUAFWFinishedEyeWorldTests.exe'
        for device in ('hardware', 'warp'):
            destination = output/f'world-{device}'
            run([exe, 'synthetic', destination, ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/mesh.hlsl',
                 device, 'unused', BASE/'world-test-programs'], f'world-{device}')
            report = destination/'result.json'
            assert read(report)['complete']
            reports.append(dict(path=str(report), sha256=sha(report), binary=str(exe), binarySHA256=sha(exe)))
    if VERSION >= 314:
        exe = INPUT/'build/vs/Release/OCUAFWFinishedWaterTests.exe'
        for device in ('hardware', 'warp'):
            destination = output/f'water-{device}'
            run([exe, device, BASE/'water-tests.json', destination], f'water-{device}')
            report = destination/'result.json'
            r = read(report)
            assert r['passed'] and r['debugWarnings'] == 0 and r['currentLayer']['passed']
            assert r['edgeFade']['passed'] and r['ownership']['passed']
            if VERSION >= 315:
                assert r['temporal']['passed'] and r['temporal']['cases'] >= 17
            if VERSION >= 317:
                assert r['appearance']['passed'] and r['appearance']['cases'] >= 15
                assert r['appearance']['waterExact'] and r['appearance']['dynamicFallbackExact']
            if VERSION >= 318:
                assert r['historyPrimary']['passed'] and r['historyPrimary']['cases'] >= 15 and r['historyPrimary']['backwardMotionVerified']
                assert r['historyPrimaryWorld']['passed'] and r['historyPrimaryWorld']['cases'] >= 10
            if VERSION >= 319:
                f=r['historyFilter']
                assert f['passed'] and f['guardCases']>=4 and f['depthExact'] and f['provenanceExact'] and f['colorRangeBounded']
                assert f['candidateRMSE'] < .8*f['baselineRMSE'] and f['nativeTargetInputs']==0
            if VERSION >= 320:
                f=r['materialMotion'];assert f['passed'] and f['nativeTargetInputs']==0 and f['sourceUnmodified']
                assert f['syntheticTemporal']['frames']>=33 and f['syntheticTemporal']['maximumStepErrorPixels']<.15
                assert f['worldConsumer']['candidateRMSE']<.2*f['worldConsumer']['baselineRMSE']
                assert f['worldConsumer']['depthExact'] and f['worldConsumer']['coverageExact']
                if VERSION >= 331:
                    assert f['referenceComparison']['fields'] == 54 and f['referenceComparison']['changedValues'] == 0
            if VERSION >= 321:
                assert len(f['distantPlanes'])==3 and f['distantWrongSurfaceRejected']
                assert all(p['accepted']>.8*p['total'] and p['flowRMSE']<.15 for p in f['distantPlanes'])
                p=f['distantFootprint']
                assert p['depthExact'] and p['coverageExact'] and p['cameraPhases']>=9
                if VERSION >= 328:
                    assert p['candidateRMSE']<min(.5,p['baselineRMSE'])
                    assert p['candidateTemporalRMSE']<min(1,p['baselineTemporalRMSE'])
                else:
                    assert p['candidateRMSE']<.4*p['baselineRMSE']
                    assert p['candidateTemporalRMSE']<.5*p['baselineTemporalRMSE']
            if VERSION >= 322:
                stability=r['waterStability'];assert stability['nativeTargetInputs']==0
                assert stability['fineRippleColor']['spatialRMSE']<3.5
                assert stability['fineRippleColor']['temporalResidualRMSE']<.85
                assert len(stability['cases'])==12
                assert all(p['frames']==13 and p['temporalResidualRMSE']<.95 for p in stability['cases'] if p['animated'])
            if VERSION >= 328:
                plane=r['planarHistory']
                assert plane['passed'] and plane['cases']==32 and plane['pixels']>=60000
                assert plane['maxDepthError']<1e-6 and plane['movingAndDisplacedSurfacesRejected']
            reports.append(dict(path=str(report), sha256=sha(report), binary=str(exe), binarySHA256=sha(exe)))
    if VERSION >= 330:
        exe = INPUT/'build/vs/Release/OCUAFWFinishedCost.exe'
        for device in ('hardware', 'warp'):
            report = output/f'background-{device}.json'
            run([exe, device, BASE/'background-tests.json', report], f'background-{device}')
            r = read(report)
            assert r['passed'] and r['cases'] == 30 and r['colorExact'] and r['depthExact'] and not r['debugWarnings']
            reports.append(dict(path=str(report), sha256=sha(report), binary=str(exe), binarySHA256=sha(exe)))
    if VERSION >= 333:
        run(['python', Path(__file__).with_name('replay_afw_final_composition.py'), '--synthetic'], 'final-composition')
        for path in sorted((BASE/'final-synthetic').glob('*/result.json')):
            r=read(path)
            assert r['passed'] and not r['debugWarnings']
            assert all(x['alphaExact'] and x['partnerUntouched'] and x['maxDifference']<=1 for x in r['results'])
            reports.append(dict(path=str(path),sha256=sha(path),binary=str(INPUT/'build/vs/Release/OCUAFWFinishedCost.exe'),
                                binarySHA256=sha(INPUT/'build/vs/Release/OCUAFWFinishedCost.exe')))
    assert before == sources(), 'Source changed during validation'
    receipt = dict(passed=True, seconds=time.monotonic()-start, commands=commands, reports=reports,
                   sources=before, inputSHA256=sha(DLL), fullHistoricalSuiteRun=False,
                   scope='direct geometry/compute/post, native source reconstruction, retained player/UI, integrated six-phase submit/timestamps and collector',
                   gamePerformanceMeasured=False, timestamp=datetime.now().astimezone().isoformat())
    write(output/'verification.json', receipt)
    print(json.dumps({k: receipt[k] for k in ('passed', 'seconds', 'fullHistoricalSuiteRun', 'gamePerformanceMeasured')}))


def closed():
    result = subprocess.run(['powershell', '-NoProfile', '-Command',
        "if(Get-Process SkyrimVR -ErrorAction SilentlyContinue){exit 1}"], capture_output=True)
    if result.returncode:
        raise RuntimeError('SkyrimVR must be closed before deployment/restoration')


def verify():
    r = read(BASE/'validation/verification.json')
    assert r['passed'] and r['sources'] == sources() and r['inputSHA256'] == sha(DLL)
    for report in r['reports']:
        assert sha(report['path']) == report['sha256'] and sha(report['binary']) == report['binarySHA256']
    pack = read(PACK)
    for p in pack['programs']:
        for item in [p['original'], *p['cameras']]:
            assert sha(item['path']) == item['sha256']
    return r


def deploy():
    closed()
    r = verify()
    backup = BASE/'backup'
    if (BASE/'deployment.json').exists():
        raise RuntimeError('Deployment already recorded; collect/restore before another deployment')
    # Conflict markers opt into other render ownership/capture paths. Preserve
    # them rather than running two experiments simultaneously.
    conflicts = [p for p in GAME.glob('*.request') if p.name.startswith(('NativePipeline', 'FinishedEye', 'AFW'))
                 or p.name in ('UIProducerCapture.request', 'HandGeometryCapture.request')]
    paths = list(dict.fromkeys([*TARGETS, INI, *conflicts, MARKER]))
    backup.mkdir(parents=True, exist_ok=False)
    files = []
    for index, p in enumerate(paths):
        b = backup/f'{index:02d}-{p.name}'
        if p.exists():
            shutil.copy2(p, b)
        files.append(dict(path=str(p), backup=str(b), existed=p.exists(), sha256=sha(p) if p.exists() else None))
    write(BASE/'deployment.json', dict(state='backed_up', files=files, candidateSHA256=r['inputSHA256'],
        coreSHA256=sha(GAME/'openvr_api.dll'), resolutionPolicy='No dimensions, SteamVR settings, FOV, or core DLL changed'))
    try:
        for p in conflicts:
            p.unlink()
        text = INI.read_bytes().decode('utf-8-sig')
        for key in BENCHMARK_KEYS:
            text, count = re.subn(rf'(?im)^{key}\s*=\s*[^\r\n]*', key+'=false', text)
            if count != 1:
                raise RuntimeError(f'Expected one {key} setting')
        INI.write_bytes(text.encode('utf-8'))
        for p in TARGETS:
            shutil.copy2(DLL, p)
        request = dict(kind='render_only_abba', output=str(BASE/'runtime'), programs=dict(path=str(PACK), sha256=sha(PACK)))
        if VERSION >= 308:
            request.update(kind='render_warp_comparison', warpPrograms=dict(path=str(BASE/'warp-programs.json'), sha256=sha(BASE/'warp-programs.json')))
        if VERSION in (316, 325):
            request['pairedCapture'] = True
        if VERSION in (323, 324, 326, 327):
            request['sourceEvidence'] = True
            if VERSION in (326,327):
                request['sourceEvidenceOffcenterWater'] = True
            if VERSION == 327:
                request['waterMaterialEvidence'] = True
        write(MARKER, request)
        deployment = read(BASE/'deployment.json')
        deployment.update(state='armed', markerSHA256=sha(MARKER), iniSHA256=sha(INI),
                          timestamp=datetime.now().astimezone().isoformat())
        assert all(sha(p) == r['inputSHA256'] for p in TARGETS)
        assert sha(GAME/'openvr_api.dll') == deployment['coreSHA256']
        write(BASE/'deployment.json', deployment)
    except Exception:
        restore()
        raise
    seconds=110 if VERSION>=308 else 75
    if VERSION in (326,327):
        print(f'V{VERSION} source diagnostic armed: same off-center waterside view, DLSS off, open/close menu once, hold for 180 seconds. Native water stage captures; no performance comparison.')
    elif VERSION in (323, 324):
        print(f'V{VERSION} upstream water test armed: settle at the waterside view, open/close menu once, hold the view for 130 seconds. Small native/reduced/native source captures; no performance comparison.')
    elif VERSION in (316, 325):
        print(f'V{VERSION} paired diagnostic armed: settle with distant water off-center, open/close menu once, hold the view for 150 seconds. Four bounded captures, no performance comparison.')
    else:
        print(f'V{VERSION} armed: load scene, let it settle, open/close menu once, hold the same view through native/black/AFW/black/native, then stay in final native for 25 more seconds before exiting. No captures.')


def restore():
    closed()
    d = read(BASE/'deployment.json')
    # Restore only the four options owned by this experiment. Preserve user
    # changes such as turning DLSS off during a run.
    restored_ini = None
    ini_file = next((f for f in d['files'] if Path(f['path']) == INI and f['existed']), None)
    if ini_file and INI.exists():
        assert sha(ini_file['backup']) == ini_file['sha256']
        original = Path(ini_file['backup']).read_bytes().decode('utf-8-sig')
        restored_ini = INI.read_bytes().decode('utf-8-sig')
        write(BASE/'restore-user-settings.json', dict(beforeSHA256=sha(INI), preservedExcept=list(BENCHMARK_KEYS)))
        for key in BENCHMARK_KEYS:
            pattern = rf'(?im)^{key}\s*=\s*[^\r\n]*'
            value = re.search(pattern, original)
            if not value:
                raise RuntimeError(f'Missing original {key}')
            restored_ini, count = re.subn(pattern, lambda _: value.group(0), restored_ini)
            if count != 1:
                raise RuntimeError(f'Expected one current {key}')
        restored_ini = restored_ini.encode('utf-8')
    for f in d['files']:
        p = Path(f['path'])
        if p == INI and restored_ini is not None:
            p.write_bytes(restored_ini)
        elif f['existed']:
            assert sha(f['backup']) == f['sha256']
            shutil.copy2(f['backup'], p)
        elif p.exists():
            p.unlink()
    for f in d['files']:
        if Path(f['path']) == INI and restored_ini is not None:
            assert INI.read_bytes() == restored_ini
            continue
        assert sha(f['path']) == f['sha256'] if f['existed'] else not Path(f['path']).exists()
    d['state'] = 'restored'
    write(BASE/'deployment.json', d)
    print('Original Input DLLs, AFW settings and request markers restored; other current settings preserved.')


def summarize(r):
    if r.get('sourceEvidence', {}).get('enabled'):
        capture = r['sourceEvidence']
        reasons = []
        if r.get('phase') != 6 or r.get('error') or not r.get('projectionStable') or not r.get('submitStable') or r.get('warp', {}).get('failure'):
            reasons.append('Incomplete or invalid source-diagnostic rendering')
        windows=capture.get('captureWindows',[0,1,5])
        expected=32 if windows==[0,1,2,5] else 24
        queued=[8,8,8,0,0,8] if expected==32 else [8,8,0,0,0,8]
        if windows not in ([0,1,5],[0,1,2,5]) or capture.get('failure') or capture.get('completed') != expected or capture.get('queuedByPhase') != queued or capture.get('busy'):
            reasons.append('Native/reduced/native source windows did not fully complete')
        if r.get('performanceBenchmark') is not False or r.get('samples'):
            reasons.append('Source diagnostic must not be used as performance evidence')
        return dict(passed=not reasons, failures=reasons, phases=[], comparison={}, performanceBenchmark=False,
            sourceEvidence=capture, dimensions=[r.get('width'), r.get('height')], warp=r.get('warp'), nativeWaterHistory=r.get('nativeWaterHistory'),
            meaning='Consecutive retained-eye water inputs/outputs; native and reduced windows are different live times, not same-state ground truth')
    if r.get('kind') == 'direct_paired_warp_diagnostic':
        capture = r.get('captures', {})
        reasons = []
        if r.get('phase') != 6 or r.get('error') or not r.get('projectionStable') or not r.get('submitStable') or r.get('warp', {}).get('failure'):
            reasons.append('Incomplete or invalid diagnostic rendering')
        if capture.get('failure') or capture.get('completed') != 4 or capture.get('keyMask') != 15 or capture.get('busy'):
            reasons.append('Both modes and both physical eyes were not fully captured')
        if r.get('performanceBenchmark') is not False or r.get('samples'):
            reasons.append('Diagnostic must not be used as performance evidence')
        return dict(passed=not reasons, failures=reasons, phases=[], comparison={}, performanceBenchmark=False,
            captures=capture, dimensions=[r.get('width'), r.get('height')], warp=r.get('warp'),
            meaning='Two same-frame native-fed reference pairs and two reduced-mode source bundles; native partner never a reconstruction input')
    if r.get('kind') == 'direct_render_and_warp_comparison':
        return summarize_warp(r)
    reasons = []
    if r.get('phase') != 4:
        reasons.append('ABBA did not finish')
    if r.get('error') or not r.get('projectionStable') or not r.get('submitStable'):
        reasons.append('projection/submission/runtime validation failed')
    samples = [s for s in r.get('samples', []) if s['valid'] and s['settled'] and s['epoch'] == r['epoch']]
    dimensions = {(s['width'], s['height']) for s in samples}
    raw_dimensions = {(s['width'], s['height']) for s in r.get('samples', [])}
    if not samples:
        reasons.append('no valid settled timestamp samples')
    elif len(dimensions) != 1:
        reasons.append('comparison resolution changed')
    phases = []
    for phase in range(4):
        subset = [s for s in samples if s['phase'] == phase]
        if len(subset) < 60:
            reasons.append(f'phase {phase}: fewer than 60 valid settled samples')
        if not subset:
            continue
        out = dict(phase=phase, reduced=phase in (1, 2), eye=0 if phase < 2 else 1, samples=len(subset))
        for name in ('gpuToSubmitMs', 'gpuWithSubmitMs', 'cpuToSubmitMs', 'cpuWithSubmitMs'):
            if name not in subset[0]:
                continue
            values = sorted(s[name] for s in subset)
            out[name] = dict(median=statistics.median(values), p10=values[int(.1*(len(values)-1))],
                             p90=values[int(.9*(len(values)-1))])
        out['medianCounts'] = {k: statistics.median(s['counts'][k] for s in subset) for k in subset[0]['counts']}
        # This is a warning of possible feed/queue-idle sensitivity, not a busy-time estimator.
        out['cpuFeedMayLimitInterpretation'] = out['cpuToSubmitMs']['median'] >= out['gpuToSubmitMs']['median']*.8
        phases.append(out)
    comparison = {}
    if not reasons:
        for metric in ('gpuToSubmitMs', 'gpuWithSubmitMs'):
            native = statistics.mean(phases[i][metric]['median'] for i in (0, 3))
            reduced = statistics.mean(phases[i][metric]['median'] for i in (1, 2))
            comparison[metric] = dict(nativeMs=native, renderOnlyMs=reduced, savedMs=native-reduced,
                reductionPercent=100*(native-reduced)/native if native else None,
                leftSavedMs=phases[0][metric]['median']-phases[1][metric]['median'],
                rightSavedMs=phases[3][metric]['median']-phases[2][metric]['median'])
    return dict(passed=not reasons, failures=reasons, phases=phases, comparison=comparison,
        meaning='Partial native-work reduction; GPU queue elapsed includes possible CPU starvation; no warp or full-post claim',
        projectionRaw=r.get('projectionRaw'), submitShape=r.get('submitShape'), dimensions=list(dimensions),
        rawDimensions=list(raw_dimensions), timestampErrors={str(code): sum(s['error']==code for s in r.get('samples', []))
            for code in sorted({s['error'] for s in r.get('samples', [])})},
        activation=r.get('activation'), lastFrame=r.get('lastFrame'), plans=r.get('plans'),
        projectionCheck=r.get('projectionCheck'), lastWorldFrame=r.get('lastWorldFrame'),
        postPasses=r.get('postPasses'), postPolicy=r.get('postPolicy'))


def water_diagnostics(warp):
    water = warp.get('water', {})
    observed = water.get('materialFramesByEye')
    ready = water.get('readyFramesByEye')
    warnings = []
    if observed is not None and ready is not None and observed != ready:
        warnings.append('Not every observed water frame supplied valid correction inputs')
    if water.get('missingBlendFrames', 0) or water.get('rejectedFrames', 0):
        warnings.append('Water coverage capture was missing or rejected on some frames')
    if water.get('invalidOpticsFrames', 0):
        warnings.append('Uniform optical fallback unavailable on some frames; inspect water/history availability separately')
    return dict(observedFramesByEye=observed, readyFramesByEye=ready,
        correctedFrames=warp.get('waterFrames'), generatedFrames=warp.get('completed'),
        sameEyeHistoryAvailableFrames=warp.get('waterSameEyeHistoryAvailableFrames'),
        warnings=warnings, visualQualityValidated=False, historyPixelAcceptanceMeasured=False)


def summarize_warp(r):
    modes = ['native', 'render_only', 'render_plus_warp', 'render_plus_warp', 'render_only', 'native']
    reasons = []
    if r.get('phase') != 6:
        reasons.append('Six-phase comparison did not finish')
    if r.get('error') or not r.get('projectionStable') or not r.get('submitStable') or r.get('warp', {}).get('failure'):
        reasons.append('Runtime/projection/reconstruction validation failed')
    samples = [s for s in r.get('samples', []) if s['valid'] and s['settled'] and s['epoch'] == r['epoch'] and not s['error']]
    stage_names = r.get('warpStageNames')
    if any(not math.isfinite(s[k]) or s[k] < 0 for s in samples
           for k in ('gpuToSubmitMs', 'gpuWithSubmitMs', 'cpuToSubmitMs', 'cpuWithSubmitMs')):
        return dict(passed=False, failures=['Invalid timestamp interval'], phases=[], comparison={})
    dimensions = {(s['width'], s['height']) for s in samples}
    if len(dimensions) != 1:
        reasons.append('No common native/reduced/warp resolution')
    phases = []
    for phase, mode in enumerate(modes):
        subset = [s for s in samples if s['phase'] == phase]
        eyes = [sum(s['eye'] == eye for s in subset) for eye in range(2)]
        if min(eyes) < 25:
            reasons.append(f'Phase {phase}: fewer than 25 settled samples per physical eye')
        if not subset:
            continue
        counts = {k: statistics.median(s['counts'][k] for s in subset) for k in subset[0]['counts']}
        reduced = mode != 'native'
        if reduced and (counts['replaced'] < 10 or counts['postReplaced'] < 1):
            reasons.append(f'Phase {phase}: reduction did not execute')
        if any(s['reduced'] != reduced for s in subset):
            reasons.append(f'Phase {phase}: sample mode does not match phase')
        if mode == 'render_plus_warp' and any(s['counts'].get('warpCompleted') != 1 or s['counts'].get('warpFailed') for s in subset):
            reasons.append(f'Phase {phase}: reconstruction did not execute on every accepted sample')
        stage_rows = []
        if stage_names is not None:
            for s in subset:
                if mode != 'render_plus_warp':
                    if s.get('warpTimestampMask') != 0:
                        reasons.append(f'Phase {phase}: unexpected reconstruction timestamps')
                    continue
                values = s.get('warpStageMs', [])
                if (len(stage_names) != 6 or len(values) != 6 or s.get('warpTimestampMask') != 127
                    or any(not math.isfinite(v) or v < 0 for v in values)
                    or sum(values) > s['gpuWithSubmitMs']-s['gpuToSubmitMs']+1e-6):
                    reasons.append(f'Phase {phase}: invalid reconstruction stage timings')
                    continue
                stage_rows.append(values)
        p = dict(phase=phase, mode=mode, reduced=reduced, samples=len(subset), physicalEyeSamples=eyes, medianCounts=counts)
        for metric in ('gpuToSubmitMs', 'gpuWithSubmitMs', 'cpuToSubmitMs', 'cpuWithSubmitMs'):
            values = sorted(s[metric] for s in subset)
            p[metric] = dict(median=statistics.median(values), p10=values[int(.1*(len(values)-1))], p90=values[int(.9*(len(values)-1))])
        if stage_rows:
            p['warpStageMs'] = {}
            for index, name in enumerate(stage_names):
                values = sorted(row[index] for row in stage_rows)
                p['warpStageMs'][name] = dict(median=statistics.median(values), p10=values[int(.1*(len(values)-1))], p90=values[int(.9*(len(values)-1))])
            p['warpMeasuredTotalMs'] = statistics.median(sum(row) for row in stage_rows)
            p['warpStageSamples'] = len(stage_rows)
        p['cpuFeedMayLimitInterpretation'] = p['cpuWithSubmitMs']['median'] >= p['gpuWithSubmitMs']['median']*.8
        phases.append(p)
    comparison = {}
    if not reasons:
        for metric in ('gpuToSubmitMs', 'gpuWithSubmitMs'):
            native = statistics.mean(phases[i][metric]['median'] for i in (0, 5))
            reduced = statistics.mean(phases[i][metric]['median'] for i in (1, 4))
            warped = statistics.mean(phases[i][metric]['median'] for i in (2, 3))
            comparison[metric] = dict(nativeMs=native, renderOnlyMs=reduced, renderPlusWarpMs=warped,
                renderSavedMs=native-reduced, warpIncrementMs=warped-reduced, netSavedMs=native-warped,
                netReductionPercent=100*(native-warped)/native if native else None)
    return dict(passed=not reasons, failures=reasons, phases=phases, comparison=comparison, dimensions=list(dimensions),
        meaning='GPU queue elapsed from player entry; WithSubmit includes reconstruction and both eye submissions. Pre-player work excluded; not GPU busy.',
        timingCaveat='ToSubmit includes selected-eye snapshots/stream output but excludes reconstruction at Submit; use WithSubmit for net comparison.',
        warpStageMeaning=r.get('warpStageMeaning'), waterDiagnostics=water_diagnostics(r.get('warp', {})),
        warp=r.get('warp'), projectionCheck=r.get('projectionCheck'), submitShape=r.get('submitShape'),
        postPasses=r.get('postPasses'), postPolicy=r.get('postPolicy'))


def collect():
    # Preserve the small live logs even if measurement validation fails.
    logs = BASE/'logs'
    logs.mkdir(parents=True, exist_ok=True)
    for name in ('OpenCompositeInput.log', 'CommunityShaders.log', 'OCUnleashedSKSE.log'):
        source = Path.home()/'Documents/My Games/Skyrim VR/SKSE'/name
        if source.exists():
            shutil.copy2(source, logs/name)
    r = read(BASE/'runtime/runtime.json')
    result = summarize(r)
    if r.get('sourceEvidence', {}).get('enabled') and result['passed']:
        try:
            from analyze_afw_source_evidence import analyze
            result['sourceAnalysis'] = analyze(BASE/'runtime/source-evidence')
        except Exception as error:
            result['passed'] = False
            result['failures'].append(f'Source capture integrity/analysis failed: {error}')
    if r.get('kind') == 'direct_paired_warp_diagnostic' and result['passed']:
        try:
            from analyze_afw_paired_capture import analyze
            result['offlineComparison'] = analyze(BASE/'runtime/captures')
        except Exception as error:
            result['passed'] = False
            result['failures'].append(f'Capture integrity/analysis failed: {error}')
    if VERSION >= 307 and result['passed']:
        if any(p['medianCounts'].get('postReplaced', 0) < 1 for p in result['phases'] if p['reduced']):
            result['failures'].append('Additional post reduction did not execute in both reduced blocks')
            result['passed'] = False
    result['runtimeSHA256'] = sha(BASE/'runtime/runtime.json')
    write(BASE/'comparison.json', result)
    print(json.dumps(result, indent=2))
    if not result['passed']:
        raise RuntimeError('No accepted performance comparison; see failure reasons')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('tests', 'verify', 'deploy', 'collect', 'restore'))
    parser.add_argument('--version', type=int, default=VERSION)
    args = parser.parse_args()
    if args.version < 303:
        parser.error('Direct benchmark versions start at 303')
    VERSION = args.version
    BASE = ARTIFACTS/f'v{VERSION}-direct-render-benchmark'
    globals()[args.action]()
