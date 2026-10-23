"""V208: audit all material attachments and separate border errors exactly."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_native_stores as engine
from verify_afw_compact_boundaries import INPUT, ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v208-material-boundaries'
PRIOR=BASE.parent/'v207-native-masks'
read,write=engine.read,engine.write
_tests,_verify,_deploy,_collect,_restore=engine.tests,engine.verify,engine.deploy,engine.collect,engine.restore
TARGETS=[1,7,71,68,69,70,72,73]


def evidence():
    r=read(PRIOR/'native-stores-report.json')
    assert r['complete'] and not r['missingPrograms']
    assert all(x['verifiedBoundPixelSnapshots'] and not x['missing'] for x in r['materialConstants'])
    rows=[]
    for c in r['comparisons']:
        if c['event']!='comparison':continue
        assert not c.get('connectedFailure') and c['bothEyesExercised']
        assert c['comparisonPipeline']['nativeRasterStores']
        for mode in ('results','connectedResults'):
            for eye in c[mode]:
                for im in eye['images']:
                    row=dict(ps=c['ps'],eye=eye['eye'],mode=mode,target=im['sourceTarget'],
                        changedPixels=im['changedPixels'],bounds=im['differenceBounds'])
                    if 'linearHDRDifference' in im:row['hdr']=im['linearHDRDifference']
                    rows.append(row)
    frames=read(PRIOR/'water-material-report.json')['runs'][0]['frames']
    assert len(frames)==2 and all(f['complete'] and not f['streamReport']['failures'] for f in frames)
    write(BASE/'v207-evidence.json',dict(comparisons=rows,materialConstants=r['materialConstants'],
        frames=[dict(frame=f['frame'],draws=f['streamReport']['draws']) for f in frames],
        outputStates=[c['candidateOutputState'] for c in r['comparisons'] if c['event']=='comparison'],
        conclusion='Ordered native-coordinate stores ran in both eyes. One material matched all inspected outputs; '
        'the other has sparse lighting differences. Existing coarse tiles cannot prove a one-pixel boundary attribution. '
        'V208 preserves all shaders and shadow bounds, audits all eight outputs and counts exact border distances.',
        performanceMeasured=False))


def prepare():
    BASE.mkdir(exist_ok=True)
    for name in ('known-programs.json','capture.request','overlay-manifest.json','shader-change-proof.json',
                 'v204-evidence.json','v205-raster-evidence.json','store-compiler-job.json',
                 'store-compiler-results.jsonl','store-overlay-manifest.json'):
        source=PRIOR/name;target=BASE/name
        if target.exists():assert sha(target)==sha(source),name
        else:shutil.copyfile(source,target)
    for name in ('overlay','store-overlay','store-bytecode'):
        if not (BASE/name).exists():shutil.copytree(PRIOR/name,BASE/name)
    evidence()
    job=read(PRIOR/'scene-job.json')
    job.update(candidateDefinition='V208 eight-output native-coordinate material audit with exact border attribution',
        comparisonColorTargets=TARGETS)
    # Two material draws, each with two comparisons. Retain the existing 8-GiB
    # cumulative readback cap; extra diagnostic attachments fit without raising it.
    formats={1:4,7:4,71:4,68:4,69:4,70:4,72:4,73:2}
    budget=job['width']*job['height']*((sum(formats.values())+4)*2+4)*4
    assert budget<8*1024**3
    write(BASE/'scene-job.json',job)
    return job


def configure():
    engine.BASE=BASE;engine.PRIOR=PRIOR;engine.prepare=prepare;engine.configure=configure;engine.verify=verify
    engine.JOB_CHANGES={'comparisonColorTargets'}
    engine.CHANGED={'AFWCompactSceneComparison.h','AFWCompactSceneTrialTests.cpp','afw_compact_native_stores.py'}
    engine.trace.BASE=BASE;engine.trace.PRIOR=PRIOR
    engine.trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    engine.trace.prepare=prepare;engine.trace.configure=configure;engine.trace.color.TARGETS=engine.trace.TARGETS
    engine.trace.mixed.BASE=BASE;engine.trace.census.VERSION=208
    engine.trace.census.ARTIFACT=BASE;engine.trace.census.verify=verify


def tests():
    configure()
    # These diagnostic executables are EXCLUDE_FROM_ALL. A normal DLL build
    # does not refresh them when a shared comparison header changes.
    targets=sorted({Path(name).stem for name in read(PRIOR/'tested-binaries.json')})
    with (BASE/'test-build.txt').open('w') as log:
        subprocess.run(['cmake','--build',str(INPUT/'build/vs'),'--config','Release',
            '--target',*targets,'--parallel','6'],check=True,stdout=log,stderr=subprocess.STDOUT)
    _tests()


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['exactBoundaryAttributionTested']
        assert read(BASE/f'scene-r32-{device}.json')['exactBoundaryAttributionTested']
    r=read(BASE/'verification.json')
    p=Path(__file__);dst=BASE/'source-snapshots'/p.name;shutil.copyfile(p,dst)
    r['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    p=BASE/'v207-evidence.json';r['assets'].append(dict(path=str(p),sha256=sha(p)))
    write(BASE/'verification.json',r)
    print('V208 verified: eight material outputs, exact border attribution, unchanged shaders and readback cap.')


def deploy():
    configure();_deploy()
    print('V208 armed; no game launch.')


def collect():
    configure();_collect()
    r=read(BASE/'native-stores-report.json');rows=[];complete=r['complete']
    for c in r['comparisons']:
        if c['event']!='comparison':continue
        for mode in ('results','connectedResults'):
            for eye in c.get(mode,[]):
                images=eye['images'];actual={im['sourceTarget']['target'] for im in images
                    if im.get('available') and im['sourceTarget']['kind']==0}
                complete &= actual==set(TARGETS)
                for im in images:
                    b=im.get('boundaryDifference');complete &= b is not None
                    if b:assert sum(b['distanceBands'].values())==im['changedPixels']
                    rows.append(dict(ps=c['ps'],eye=eye['eye'],mode=mode,target=im['sourceTarget'],
                        changedPixels=im.get('changedPixels'),boundary=b,hdr=im.get('linearHDRDifference')))
    write(BASE/'material-boundaries-report.json',dict(complete=complete,comparisons=rows,
        allMaterialOutputs=TARGETS,performanceMeasured=False,wholePipelineReady=False))


def restore():
    configure();_restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
