"""V152-V155: bounded native-size routing control, not a savings benchmark.

Reuses the receipt-backed native census deployment/restore operations. No game
launch, resolution override, shader replacement, or CS binary change.
"""
import argparse
from datetime import datetime
import json
from pathlib import Path
import shutil

import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha
from prepare_afw_compact_routes import prepare

VERSION = 155
BASE = ROOT/f'OpenCompositeSkyrimVR/tests/artifacts/v{VERSION}-compact-routing'
MARKER = GAME/'NativePipelineReplay.request'


def read(path):
    return json.loads(Path(path).read_text())


def verify():
    original = baseline()
    sources = installed_sources()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll') == census.ORIGINAL_CS
    if VERSION >= 155:
        capture = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v154-compact-routing/runtime/139624-1721917328/execution.jsonl'
        prepare(base=BASE,capture=capture)
    elif VERSION >= 154:
        capture = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v153-compact-routing/runtime/138600-1721132546/execution.jsonl'
        prepare(base=BASE,capture=capture)
    else:
        prepare(base=BASE)
    # Retain the earlier native-post proof unchanged. CMake is intentionally
    # extended by this iteration; all other V151 component sources must match.
    previous = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v151-cache-boundaries/verification.json'
    old = read(previous)
    assert old['passed'] and not old['wholePipelineReady'] and not old['performanceMeasured']
    for item in old['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name != 'CMakeLists.txt':
            assert sha(Path(item['path'])) == item['sha256']
    for item in old['assets']:
        assert sha(Path(item['path'])) == item['sha256']
    assets = [previous, BASE/'routes.json']
    for device in ('hardware', 'warp'):
        p = BASE/f'{device}.json'
        r = read(p)
        assert r['passed'] and r['device'] == device and r['chains'] == 3
        assert r['pixelsCompared'] == 5394 and r['negativeChecks'] == 32 and r['transferChecks'] == 20
        assert r['nativeImagesUnchanged'] and r['debugWarnings'] == 0
        assets.append(p)
        p = BASE/f'mirror-{device}.json'
        r = read(p)
        assert r['passed'] and r['device'] == device and r['comparisons'] == 2 and r['pixelsPerComparison'] == 1323
        assert all(r[k] for k in ('exactPixels','recursiveCommandsExcluded','nativeStatePreserved','earlyQueryGuard','boxedCopyAndClear'))
        assert r['debugWarnings'] == 0 and not r['wholePipelineReady'] and not r['performanceMeasured']
        if VERSION >= 153:
            assert r['startupDevices'] == 3 and r['deviceQueriesIndependent'] and r['threadProtectionChangesCovered'] == 9
            assert r['queryBoundaryEntryChanges'] > 0
        if VERSION >= 154:
            assert r['readOnlyQueriesPreserved'] and r['imageDifferencesLocalized'] and r['postCheckpoints'] == 6
        if VERSION >= 155:
            assert r['visibleCaptureAdmission'] and r['blankFramesExcluded']
            p = BASE/f'shadow-repeat-{device}.json'
            repeat = read(p)
            assert repeat['passed'] and repeat['unmodifiedNativeShader'] and repeat['immutableIdenticalInputs']
            assert repeat['liveProbePreservesBindings'] and repeat['companionInputErrorDetected'] and repeat['debugWarnings'] == 0
            assert all(v['available'] for v in repeat['comparisons'])
            assets.append(p)
            p = BASE/f'mirror-{device}.json'
        assets.append(p)
        capture = Path(r['capture'])
        comparisons = [json.loads(s) for s in (capture/'routing-control.jsonl').read_text().splitlines()]
        if VERSION >= 154:
            checkpoints = [r for r in comparisons if r['event'] == 'checkpoint']
            assert len(checkpoints) == 6 and all(r['image']['available'] and r['image']['changedBytes'] == 0 for r in checkpoints)
        for row in comparisons:
            if row['event'] != 'comparison':
                continue
            assert not row['failures'] and row['lateAllocations'] == 1 and row['mirroredCommands'] == 3
            if VERSION >= 153:
                assert row['replayComplete'] and row['firstQueryBlock'] is None
                assert row['queryState']['contexts'] == 3
            assert row['image']['changedChannels'] == 0 and row['image']['available'] and row['finalExportObserved']
            if VERSION >= 155:
                assert row['image']['nativeContent']['visible']
            for key in ('nativePreview','mirrorPreview'):
                preview = capture/row['image'][key]
                assert preview.read_bytes()[:2] == b'BM'
                assets.append(preview)
        assets += [capture/'routing-control.jsonl', capture/'execution.jsonl']
        p = BASE/f'passive-{device}.json'
        r = read(p)
        assert r['passed'] and r['pixelsUnchanged'] == 663 and r['commands'] == 4 and r['debugWarnings'] == 0
        assert r['handoffPixelsUnchanged'] == 3536 and r['constantRangesPreserved'] and r['directAndIndirectObserved']
        assets.append(p)
    names = ['AFWCompactResourceMap.h','AFWCompactBindingScope.h','AFWCompactTransfers.h','AFWNativeMirror.h',
             'AFWReplayQueryGuard.h','AFWNativeExecutionCapture.h','AFWEngineEye.h','Main.cpp',
             'AFWCompactTargetRegistry.h','AFWCompactWorkDomain.h','AFWCompactShaderBank.h',
             'AFWNativeResourceObserver.h','AFWDrawObserver.h','AFWComputeReadObserver.h']
    if VERSION >= 154:
        names += ['AFWQueryDrawEffects.h','AFWImageComparison.h']
    if VERSION >= 155:
        names += ['AFWShadowRepeatProbe.h']
    files = [INPUT/'src'/n for n in names]
    files += [INPUT/'tests'/n for n in ('AFWCompactResourceMapTests.cpp','AFWNativeMirrorTests.cpp','AFWNativeExecutionTests.cpp')]
    if VERSION >= 155:
        files.append(INPUT/'tests/AFWNativeShadowRepeatTests.cpp')
        assets += [INPUT/'build/vs/Release/OCUAFWNativeShadowRepeatTests.exe',BASE/'shadow-repeat-job.json']
    files += [INPUT/'CMakeLists.txt',Path(__file__),Path(__file__).with_name('prepare_afw_compact_routes.py')]
    snapshots = BASE/'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    receipts = []
    for p in files:
        copy = snapshots/p.name
        shutil.copyfile(p,copy)
        receipts.append(dict(path=str(p),snapshot=str(copy),sha256=sha(p)))
    for name in ('OpenCompositeInput.dll','OCUAFWNativeMirrorTests.exe','OCUAFWCompactResourceMapTests.exe','OCUAFWNativeExecutionTests.exe'):
        assets.append(INPUT/'build/vs/Release'/name)
    census.write(BASE/'known-programs.json',census.known_programs())
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=original['files'],
        installedSourcesUnchanged=len(sources),sourceFiles=receipts,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],
        nativeSizeControl=True,wholePipelineReady=False,performanceMeasured=False,gameLaunched=False))
    print(f'V{VERSION} verified: native-size routing control; compact pipeline and performance remain unqualified.')


def configure():
    census.VERSION = VERSION
    census.ARTIFACT = BASE
    census.verify = verify


def deploy():
    configure()
    census.deploy()
    path = BASE/'deployment.json'
    receipt = read(path)
    # Extend the recovery receipt before creating the extra opt-in marker.
    receipt['created'].append(str(MARKER))
    receipt.update(nativeSizeControl=True,offscreenReplayFrames=2,performanceMeasured=False)
    census.write(path,receipt)
    MARKER.write_text('native-size-routing-control-v1\n',encoding='ascii')
    print(f'V{VERSION} replay marker armed; no game launch. Two native-size offscreen comparisons, world and menu.')


def collect():
    configure()
    census.collect()
    receipt = read(BASE/'deployment.json')
    reports = []
    for folder in (GAME/'NativePipelineCapture').iterdir():
        if not folder.is_dir() or folder.name in receipt['preexistingRuns']:
            continue
        p = folder/'routing-control.jsonl'
        if not p.exists():
            continue
        target = BASE/'runtime'/folder.name
        target.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(p,target/p.name)
        rows = [json.loads(s) for s in p.read_text().splitlines()]
        for row in rows:
            for key in ('nativePreview','mirrorPreview'):
                name = row.get('image',{}).get(key)
                if name:
                    assert Path(name).name == name
                    src = folder/name
                    assert src.stat().st_size < 8*1024*1024
                    shutil.copyfile(src,target/name)
        comparisons = [r for r in rows if r.get('event') == 'comparison']
        complete = (len(comparisons) == 2 and {r['phase'] for r in comparisons} == {3,4}
                    and all(r.get('replayComplete') and r.get('mirroredCommands',0)>0
                            and not r['failures'] and r['image'].get('available') for r in comparisons))
        visible = VERSION < 155 or all(r['image'].get('nativeContent',{}).get('visible',False) for r in comparisons)
        differences = [r for r in rows if r.get('event') == 'checkpoint' and r['image'].get('changedBytes',0)]
        reports.append(dict(path=str(target),rows=rows,renderingCompared=complete,
                            visibleSceneCompared=complete and visible,
                            shadowRepeats=[r for r in rows if r.get('event') == 'shadow_repeat'],
                            firstObservedCheckpointDifference=differences[0] if differences else None,
                            nativeSizeControlPassed=complete and visible and all(r['image']['changedChannels']==0 for r in comparisons)))
    census.write(BASE/'routing-report.json',dict(runs=reports,nativeSizeControl=True,wholePipelineReady=False,performanceMeasured=False))
    # Full checkpoint rows/byte samples remain in the report. Keep console output bounded.
    for r in reports:
        print(json.dumps(dict(path=r['path'],renderingCompared=r['renderingCompared'],nativeSizeControlPassed=r['nativeSizeControlPassed'],
            visibleSceneCompared=r['visibleSceneCompared'],
            shadowRepeats=[dict(phase=s['phase'],commandIndex=s['commandIndex'],
                depth=s['comparison']['inputComparisons']['depth'].get('changedPixels'),
                depthAvailable=s['comparison']['inputComparisons']['depth'].get('available'),
                outputBefore=s['comparison']['inputComparisons']['outputBefore'].get('changedPixels'),
                nativeRepeat=s['comparison']['repeatA_vs_repeatB'].get('changedPixels'),
                nativeVsRepeat=s['comparison']['native_vs_repeatA'].get('changedPixels')) for s in r['shadowRepeats']],
            comparisons=[{k:v for k,v in row.items() if k not in ('image','nativeQueryOnlyDetails')} |
                         dict(image={k:v for k,v in row['image'].items() if k not in ('changedPixelsPerTile16x16','examples')})
                         for row in r['rows'] if row.get('event')=='comparison'],
            checkpointCount=sum(row.get('event')=='checkpoint' for row in r['rows'])),indent=2))


def restore():
    configure()
    census.restore()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('verify','deploy','collect','restore'))
    parser.add_argument('--version',type=int,choices=(152,153,154,155),default=155)
    args=parser.parse_args()
    VERSION=args.version
    BASE=ROOT/f'OpenCompositeSkyrimVR/tests/artifacts/v{VERSION}-compact-routing'
    globals()[args.action]()
