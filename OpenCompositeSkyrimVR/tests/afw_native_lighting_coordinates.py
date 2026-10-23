"""V251: keep native deferred position arithmetic on single-eye textures."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

import afw_native_lighting_audit as previous
from afw_deferred_coordinates import patch
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v251-deferred-coordinates'
PRIOR=BASE.parent/'v250-native-lighting-audit'
NATIVE=Path(previous.read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
PROGRAM='d7653261e18ac7163c17fae0f4d9e0b2ea3fe252d19ab9e4756ce945a5c8fb26'


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=251;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'deferredCoordinateProgram','deferredCoordinateSourceTree'}
    engine.CHANGED={'AFWCompactComputeChainTests.cpp','AFWCompactSceneTrial.h','AFWCompactManifestTests.cpp'}


def sources():
    BASE.mkdir(exist_ok=True)
    # Keep the inherited overlay intact for its existing fixtures and hashes.
    # Only this explicitly recorded compiler overlay contains the new source.
    folder=BASE/'lighting-overlay'
    for item in read(PRIOR/'overlay-manifest.json')['overlayFiles']:
        source=PRIOR/'overlay'/item['path'];assert sha(source)==item['sha256']
        destination=folder/item['path'];destination.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(source,destination)
    path=folder/'DeferredCompositeCS.hlsl';path.write_text(patch(path.read_text()))
    write(BASE/'lighting-overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(folder).as_posix(),sha256=sha(p))
        for p in sorted(folder.rglob('*')) if p.is_file()]))
    job=read(BASE.parent/'v168-connected-compute/camera-job.json')
    job['requests']=[r for r in job['requests'] if r['nativeSHA256']==PROGRAM]
    assert len(job['requests'])==1
    job['bytecodeOutput']=str(BASE/'lighting-bytecode');write(BASE/'lighting-compiler-job.json',job)


def compile():
    sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(NATIVE),str(BASE/'lighting-overlay'),
        str(BASE/'lighting-compiler-job.json'),str(BASE/'lighting-overlay-manifest.json'),str(BASE/'lighting-compiler-results.jsonl')],check=True)
    write(BASE/'lighting-compilation.json',{name:sha(BASE/name) for name in
        ('lighting-compiler-job.json','lighting-overlay-manifest.json','lighting-compiler-results.jsonl')})


def variants():
    for name,digest in read(BASE/'lighting-compilation.json').items():assert sha(BASE/name)==digest
    rows=[json.loads(line) for line in (BASE/'lighting-compiler-results.jsonl').read_text().splitlines()]
    assert len(rows)==1
    r=rows[0];assert r['native']['matched'] and r['native']['reproducedSHA256']==PROGRAM
    assert len(r['variants'])==2 and {v['eye'] for v in r['variants']}=={0,1}
    assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
    return [dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in sorted(r['variants'],key=lambda v:v['eye'])]


def prepare():
    configure();job=_prepare();new=variants()
    old=read(PRIOR/'scene-job.json')
    replacement=dict(next(p for p in job['programs'] if p['original']['sha256']==PROGRAM))
    assert replacement['connectedCompute']=='deferred_composite' and replacement['stage']==2
    replacement['cameras']=new
    job['deferredCoordinateProgram']=replacement
    # Source identity describes the compiler overlay actually used, including
    # the new deferred file; the production dimensions/ownership do not change.
    tree={}
    for folder in (NATIVE,BASE/'lighting-overlay'):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    payload=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();payload+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['deferredCoordinateSourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='V251 deferred compute keeps original virtual stereo UV arithmetic and dynamic eye selection while all storage and dispatch work remain single-eye; independent lighting and post controls retained'
    allowed=('deferredCoordinateProgram','deferredCoordinateSourceTree','candidateDefinition')
    assert {k:v for k,v in old.items() if k not in allowed}=={k:v for k,v in job.items() if k not in allowed}
    write(BASE/'scene-job.json',job)
    prior=read(PRIOR/'native-lighting-report.json');assert prior['coverage'] and not prior['complete']
    assert all(s['exact']==(s['stage']=='burley_sss') for f in prior['frames'] for s in f['stages'])
    files=[PRIOR/n for n in ('scene-job.json','native-lighting-report.json','native-screen-repeat-report.json')]
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v250-lighting-proof.json',dict(changedPrograms=[PROGRAM],files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    exe=INPUT/'build/vs/Release/OCUAFWCompactComputeChainTests.exe'
    for device in ('hardware','warp'):
        with (BASE/f'lighting-coordinates-{device}.txt').open('w') as log:
            subprocess.run([str(exe),device,str(BASE/f'lighting-coordinates-{device}.json'),str(NATIVE),str(BASE/'overlay'),
                str(BASE.parent/'v167-connected-raster-phase/overlay'),str(BASE/'lighting-overlay')],check=True,stdout=log,stderr=subprocess.STDOUT)
    with (BASE/'lighting-coordinate-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_deferred_coordinates.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'lighting-coordinate-tests.json',dict(passed=True,testCases=4))


def verify():
    configure();_verify();job=read(BASE/'scene-job.json');new=variants()
    assert job['deferredCoordinateProgram']['cameras']==new
    assert read(BASE/'lighting-coordinate-tests.json')==dict(passed=True,testCases=4)
    paths=[]
    for device in ('hardware','warp'):
        p=BASE/f'lighting-coordinates-{device}.json';r=read(p);assert r['passed'] and not r['debugWarnings']
        proof=r['deferredCoordinates'];assert proof['passed'] and proof['oldChangedComponents']>0
        assert len(proof['cases'])==16 and all(x['changedComponents']==0 and x['maxError']==0 for x in proof['cases'] if x['candidate'])
        paths.append(p)
        m=read(BASE/f'manifest-{device}.json')
        assert m['deferredCoordinatePolicyTested'] and m['createdDeferredCoordinateShaders']==2
    for item in read(BASE/'v250-lighting-proof.json')['files']:assert sha(Path(item['path']))==item['sha256']
    for item in read(BASE/'lighting-overlay-manifest.json')['overlayFiles']:assert sha(BASE/'lighting-overlay'/item['path'])==item['sha256']
    result=read(BASE/'verification.json')
    for source in (INPUT/'tests/AFWDeferredCoordinatesTests.h',):
        snapshot=BASE/'source-snapshots'/source.name;shutil.copyfile(source,snapshot)
        result['sourceFiles'].append(dict(path=str(source),snapshot=str(snapshot),sha256=sha(source)))
    paths += [Path(__file__),Path(__file__).with_name('afw_deferred_coordinates.py'),Path(__file__).with_name('test_afw_deferred_coordinates.py')]
    paths += [BASE/n for n in ('v250-lighting-proof.json','lighting-compilation.json','lighting-compiler-job.json','lighting-overlay-manifest.json',
        'lighting-compiler-results.jsonl','lighting-coordinate-tests.json')]
    paths += [p for folder in ('lighting-overlay','lighting-bytecode') for p in (BASE/folder).rglob('*') if p.is_file()]
    result['assets'] += [dict(path=str(p),sha256=sha(p)) for p in paths]
    write(BASE/'verification.json',result)
    print('V251 verified: one reviewed shader change, native-coordinate motion regression exact, no larger textures or dispatches.')


def collect():
    configure();previous.collect()
    report=read(BASE/'native-lighting-report.json')
    headers=[r for _,r in events(BASE) if r.get('event')=='header' and 'deferredCoordinateCameras' in r]
    report['appliedCoordinateCameras']=(bool(headers) and all(r['deferredCoordinateCameras']==read(BASE/'scene-job.json')['deferredCoordinateProgram']['cameras'] for r in headers))
    report['complete'] &= report['appliedCoordinateCameras']
    write(BASE/'native-lighting-coordinates-report.json',report)
    print('V251 exact original-coordinate lighting:',report['complete'])


def deploy():
    configure();previous.deploy();print('V251 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
