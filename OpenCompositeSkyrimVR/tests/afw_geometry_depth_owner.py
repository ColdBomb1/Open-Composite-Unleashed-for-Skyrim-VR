"""V220: remove translated depth prepass and material depth residuals."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_material_residual_depth as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v220-geometry-depth-owner'
PRIOR = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v219-material-residual-depth'
read, write = previous.read, previous.write
_prepare, _verify, _tests = previous.prepare, previous.verify, previous.tests


def prepare():
    configure()
    BASE.mkdir(exist_ok=True)
    # No shader code changes. Retain the qualified compiler outputs/proofs;
    # their original paths and bytecode hashes remain immutable.
    for name in ('camera-job.json','camera-results.jsonl','compiled-shadow.json',
                 'screen-compiler-job.json','screen-compiler-results.jsonl',
                 'screen-compiler-proof.json','screen-overlay-manifest.json',
                 'residual-compiler-proof.json'):
        source, target = PRIOR/name, BASE/name
        if target.exists():
            assert sha(source)==sha(target),name
        else:
            shutil.copyfile(source,target)
    evidence=read(PRIOR/'material-residual-depth-report.json')
    assert evidence['complete'] and evidence['routeCoverage']
    job=_prepare()
    assert job['programs']==read(PRIOR/'scene-job.json')['programs']
    job.update(nativeGeometryDepthOwner=True,
               candidateDefinition='V220 independent depth owner replaces translated prepass and material depth residuals')
    write(BASE/'scene-job.json',job)
    write(BASE/'v219-evidence.json',dict(source=str(PRIOR/'material-residual-depth-report.json'),
        sha256=sha(PRIOR/'material-residual-depth-report.json'),complete=True))
    notes=read(BASE/'implementation-notes.json')
    notes.update(purpose=__doc__,translatedDepthPrepassRemoved=True,compactMaterialDepthResiduals=False,
        remainingGeometry='Non-material color consumers still render in the compact raster domain.',
        limitations=['Offscreen correctness/removal test; native display is unchanged.',
                     'Residual consumers now use cropped independently rendered depth. Their correctness requires this test.',
                     'Not an end-to-end performance measurement.'])
    write(BASE/'implementation-notes.json',notes)
    return job


def configure():
    previous.BASE=BASE
    # Existing shader qualification still refers to V218. The generic source
    # and job freeze, however, compares this change against deployed V219.
    previous.prepare=prepare
    previous.configure=configure
    engine=previous.engine
    engine.BASE=BASE;engine.PRIOR=PRIOR
    engine.prepare=prepare;engine.configure=configure;engine.verify=verify
    engine.JOB_CHANGES={'nativeGeometryDepthOwner'}
    engine.CHANGED={'AFWCompactDepthStream.h','AFWCompactSceneTrial.h',
                    'AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}
    engine.trace.BASE=BASE;engine.trace.PRIOR=PRIOR
    engine.trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    engine.trace.prepare=prepare;engine.trace.configure=configure
    engine.trace.color.TARGETS=engine.trace.TARGETS
    engine.trace.mixed.BASE=BASE;engine.trace.census.VERSION=220
    engine.trace.census.ARTIFACT=BASE;engine.trace.census.verify=verify


def tests():
    configure();_tests()
    with (BASE/'geometry-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_geometry_depth_owner.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'geometry-collector-tests.json',dict(passed=True,testCases=10))


def verify():
    configure();_verify()
    job=read(BASE/'scene-job.json');assert job['nativeGeometryDepthOwner']
    boundaries=[]
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['nativeGeometryDepthOwnerTested']
        assert read(BASE/f'manifest-{device}.json')['nativeGeometryDepthOwnerPolicyTested']
        trace=BASE/f'scene-{device}.json.assets/geometry-depth-owner.jsonl'
        rows=[json.loads(line) for line in trace.read_text().splitlines()]
        routes=[r for r in rows if r['event']=='native_geometry_route_end']
        streams=[r for r in rows if r['event']=='depth_stream_end']
        assert len(routes)==len(streams)==2
        for index,(route,stream) in enumerate(zip(routes,streams)):
            assert route['frame']==stream['frame']==970+index
            r=route['report'];s=stream['report']
            assert r['depthOnlyDelegated']==index and r['materialDepthDelegated']==1-index
            assert r['geometryDepthImports']==s['geometryDepthImports']==1
            assert s['draws']==1 and s['residualMaterialDepthDraws']==0 and not s['failures']
        boundaries.append(dict(device=device,trace=str(trace),sha256=sha(trace),frames=routes))
    write(BASE/'geometry-boundary-tests.json',dict(passed=True,devices=boundaries))
    assert read(BASE/'geometry-collector-tests.json')==dict(passed=True,testCases=10)
    evidence=read(BASE/'v219-evidence.json')
    assert sha(Path(evidence['source']))==evidence['sha256']
    result=read(BASE/'verification.json')
    for source in (Path(__file__),Path(__file__).with_name('test_afw_geometry_depth_owner.py'),
                   BASE/'v219-evidence.json',BASE/'geometry-boundary-tests.json',BASE/'geometry-collector-tests.json'):
        result['assets'].append(dict(path=str(source),sha256=sha(source)))
    result['freshValidationReports']+=2
    result.update(nativeGeometryDepthOwner=True,performanceMeasured=False,wholePipelineReady=False)
    write(BASE/'verification.json',result)
    print('V220 verified: independent depth replaces duplicate geometry; native display and all shaders unchanged.')


def analyze_routes(folder):
    material=read(folder/'material-depth-lifecycle-report.json')
    expected={(r['run'],r['frame']):r for r in material['expectedMaterials']}
    depth={k:dict(draws=0,programs={}) for k in expected}
    writable={k:dict(draws=0,programs={}) for k in expected}
    events=[];routes=[]
    def writes(policy,flags=0):
        return ((policy['depthEnabled'] and policy['depthWriteMask']!=0 and not flags&1) or
            (not flags&2 and policy['stencilEnabled'] and policy['stencilWriteMask']!=0 and
             (policy['frontOperations']!=[1,1,1] or policy['backOperations']!=[1,1,1])))
    for file in (folder/'runtime').glob('*/compact-scene.jsonl'):
        with file.open() as source:
            for line in source:
                row=json.loads(line)
                if row.get('event')=='native_geometry_route_end':events.append(dict(run=file.parent.name,**row))
                if row.get('event')=='native_material_route_end':routes.append(dict(run=file.parent.name,**row))
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        states={};roots={}
        with file.open() as source:
            for line in source:
                row=json.loads(line);key=(file.parent.name,row.get('frame'))
                if row.get('event')=='state':states[row['id']]=row
                if row.get('event')=='native_targets':
                    roots[key]=next(s['resource'] for s in row['slots'] if s['kind']==1 and s['target']==0)
                if row.get('event')!='command' or key not in expected or row.get('kind') not in (2,3):continue
                state=states[row['state']];outputs=state.get('outputs',[]);policy=state.get('depthStencil')
                assert policy is not None,'Missing captured native depth/stencil policy'
                image=(state.get('depth') or {}).get('resource')
                if image!=roots.get(key):continue
                if not any(outputs):
                    desc=state['depth'].get('descriptor')
                    assert desc and len(desc)>=3,'Missing captured native DSV flags'
                    if not writes(policy,desc[2]):continue
                    target=depth[key]
                elif len(outputs)==8 and all(outputs) and writes(policy):target=writable[key]
                else:continue
                ps=state.get('ps') or {};name=ps.get('sha256','none')
                target['draws']+=1;target['programs'][name]=target['programs'].get(name,0)+1
    valid=len(events)==len(routes)==len(expected)==2
    valid &= {(r['run'],r['frame']) for r in events}==set(expected)
    valid &= {(r['run'],r['frame']) for r in routes}==set(expected)
    for event in events:
        key=(event['run'],event['frame']);report=event['report']
        if key not in expected:valid=False;continue
        valid &= (report['depthOnlyDelegated']==depth[key]['draws']>0 and
                  report['depthOnlyPrograms']==depth[key]['programs'] and
                  report['materialDepthDelegated']==writable[key]['draws']>0 and
                  report['materialDepthPrograms']==writable[key]['programs'] and
                  report['geometryDepthImports']>0)
    for event in routes:
        key=(event['run'],event['frame']);report=event['report']
        if key not in expected:valid=False;continue
        valid &= (report['nativeOwnerCommittedDraws']==report['materialDraws']==expected[key]['draws'] and
                  report['retainedDepthWritingDraws']==report['residualDepthDraws']==0 and
                  report['delegatedReadOnlyDraws']+writable[key]['draws']==expected[key]['draws'])
    streams=material['streams']
    valid &= len(streams)==2 and {(r['run'],r['frame']) for r in streams}==set(expected)
    for stream in streams:
        report=stream['report'];valid &= (report['geometryDepthImports']>0 and
            report['residualMaterialDepthDraws']==0 and not report['failures'] and report['mainValid'])
    return dict(routeCoverage=bool(valid),frames=events,
        expected=[dict(run=k[0],frame=k[1],depthOnly=depth[k],materialDepth=writable[k]) for k in expected],
        removedTranslatedDraws=sum(d['draws'] for d in depth.values())+sum(d['draws'] for d in writable.values()))


def collect():
    configure();previous.collect()
    result=analyze_routes(BASE)
    material=read(BASE/'material-depth-lifecycle-report.json')
    isolation=read(BASE/'screen-shadow-isolation-report.json')
    result.update(independentInputControlsComplete=isolation['diagnosticComplete'],
        depthConsumersExact=material['consumersComplete'],
        complete=bool(result['routeCoverage'] and isolation['diagnosticComplete'] and material['consumersComplete']),
        performanceMeasured=False,wholePipelineReady=False,
        note='Removal test: native reference remains; no translated depth-only draws or material residuals. Other color geometry remains.')
    write(BASE/'geometry-depth-owner-report.json',result)
    print('V220 independent geometry depth owner complete:',result['complete'])


def deploy():
    configure();previous.previous.previous._deploy()
    print('V220 armed; no game launch.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
