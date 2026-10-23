"""Offline investigation: isolate native vertex arithmetic (not selected for deployment).

Reuses the validated V175 runtime and post chain. Native VS bytecode is copied
with only its physical-eye assignment specialized; original files stay intact.
"""
import argparse
from datetime import datetime
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_query_coverage as common
from prepare_afw_native_vertex import prepare_eye
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, sha

PRIOR = common.BASE
BASE = PRIOR.parent/'v176-native-vertex'
READ = common.read
base_prepare = common.prepare
base_verify = common.verify
base_deploy = common.deploy


def prepare():
    job = base_prepare()
    proofs = []
    variants = {}
    folder = BASE/'vertex-bytecode'
    folder.mkdir(exist_ok=True)
    for p in job['programs']:
        if p['stage'] != 0 or not p.get('nativeRasterCoordinates'):
            continue
        original = p['original']
        code = Path(original['path']).read_bytes()
        pair = []
        evidence = []
        for eye in (0, 1):
            new, proof = prepare_eye(code, original['sha256'], eye)
            digest = hashlib.sha256(new).hexdigest()
            path = folder/(digest+'.dxbc')
            path.write_bytes(new)
            pair.append(dict(path=str(path), sha256=digest))
            evidence.append(dict(eye=eye, sha256=digest, **proof))
        p['cameras'] = pair
        p['recipe'] = hashlib.sha256((p['recipe']+sha(Path(__file__).with_name('prepare_afw_native_vertex.py'))).encode()).hexdigest()
        variants[original['sha256']] = pair
        proofs.append(dict(original=original, eyes=evidence))
    assert len(proofs) == 43
    job['candidateDefinition'] = 'V175 connected pipeline with native vertex instructions and only physical-eye assignment specialized'
    common.census.write(BASE/'scene-job.json', job)
    common.census.write(BASE/'vertex-proof.json', dict(programs=proofs, changedInstructionsPerVariant=1,
        performanceMeasured=False, nativeFilesUnchanged=True))
    observed_path = PRIOR.parent/'v144-observed-scene-constants/observed-instances.json'
    receipt = READ(observed_path.parent/'verification.json')
    assert sha(observed_path) == receipt['observedReportSHA256']
    observed = READ(observed_path)
    observed['cases'] = [r for r in observed['cases'] if r['nativeSHA256'] in variants]
    assert {r['nativeSHA256'] for r in observed['cases']} == set(variants)
    observed['nativeRasterCoordinates'] = True
    controls = {p['original']['sha256']: p['cameras'] for p in READ(PRIOR/'scene-job.json')['programs']}
    for label, bank in (('control', controls), ('candidate', variants)):
        for row in observed['cases']:
            row['variants'] = [dict(eye=e, bytecodeFile=v['path'], sha256=v['sha256'], compatibleABI=True) for e,v in enumerate(bank[row['nativeSHA256']])]
        common.census.write(BASE/f'vertex-{label}-job.json', observed)
    return job


def tests():
    prepare()
    # No production C++ or DLL changes. Reuse runtime fixtures only with their
    # original content hashes; record fresh candidate-specific checks separately.
    receipt = READ(PRIOR/'verification.json')
    assets = {r['path']:r['sha256'] for r in receipt['assets']}
    for device in ('hardware', 'warp'):
        for name in ('scene','scene-r32','depth-chain','compute-chain','post-chain','resource-map','passive','native-mirror','native-resource','pattern','pattern-active'):
            source = PRIOR/f'{name}-{device}.json'
            assert sha(source) == assets[str(source)]
            shutil.copyfile(source, BASE/source.name)
    native = READ(PRIOR.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource']
    binary = INPUT/'build/vs/Release'
    for device in ('hardware', 'warp'):
        for label in ('control','candidate'):
            subprocess.run([str(binary/'OCUAFWObservedSceneConstantsTests.exe'), device, native,
                str(BASE/'overlay'), str(BASE/f'vertex-{label}-job.json'), str(BASE/f'vertex-{label}-{device}.json')], check=True)
        subprocess.run([str(binary/'OCUAFWCompactPostChainTests.exe'), device,
            str(BASE/'scene-job.json'), str(BASE/f'candidate-post-{device}.json')], check=True)


def verify():
    base_verify()
    receipt = READ(BASE/'verification.json')
    assert receipt['candidateInputSHA256'] == READ(PRIOR/'verification.json')['candidateInputSHA256']
    reports = []
    for device in ('hardware','warp'):
        for label in ('control','candidate'):
            path = BASE/f'vertex-{label}-{device}.json'
            r = READ(path)
            assert r['passed'] and r['debugWarnings'] == 0 and r['programs'] == 43
            assert r['nativeRasterCoordinates'] and r['clipAndCullCompared']
            assert r['singleCameraIARatio'] == .5 and r['singleCameraVSInvocationRatio'] <= .5
            assert r['negativeControls'] > 0 and r['sceneLeaseRestoresNativeVSAndIA']
            reports.append(path)
        path = BASE/f'candidate-post-{device}.json'
        r = READ(path)
        assert r['passed'] and r['debugWarnings'] == 0 and r['finalCompositionTested']
        reports.append(path)
    extra = reports+[BASE/'vertex-proof.json',BASE/'vertex-candidate-job.json',BASE/'vertex-control-job.json']
    extra += list((BASE/'vertex-bytecode').glob('*.dxbc'))
    extra += [INPUT/'build/vs/Release/OCUAFWObservedSceneConstantsTests.exe']
    receipt['assets'] += [dict(path=str(p),sha256=sha(p)) for p in extra]
    for p in (Path(__file__), Path(__file__).with_name('prepare_afw_native_vertex.py'),
              INPUT/'tests/AFWObservedSceneConstantsTests.cpp'):
        dst = BASE/'source-snapshots'/p.name
        shutil.copyfile(p,dst)
        receipt['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    receipt['freshCandidateReports'] = [str(p) for p in reports]
    receipt['reusedRuntimeReports'] = '22 V175 reports: identical runtime DLL and production sources'
    common.census.write(BASE/'verification.json',receipt)


def configure():
    common.color.TARGETS=common.TARGETS
    common.mixed.BASE=BASE
    common.census.VERSION=176
    common.census.ARTIFACT=BASE
    common.census.verify=verify


def deploy():
    # Shared deployment preserves game/Vortex hardlinks and records backups.
    base_deploy()


common.BASE=BASE
common.PRIOR=PRIOR
common.prepare=prepare
common.configure=configure

if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('prepare','tests'))
    action=p.parse_args().action
    if action in ('collect','restore'):getattr(common,action)()
    else:globals()[action]()
