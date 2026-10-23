"""V269: retain local-player deformation from the private real-eye draw."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_owned_warp as owned
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v269-retained-player'
PRIOR = BASE.parent / 'v268-warp-coverage'
REGRESSION = BASE.parent / 'v269-regression'
read, write = owned.read, owned.write
_configure = owned.configure
CHANGED = {'Main.cpp', 'CMakeLists.txt', 'AFWNativeCoordinateDepth.h', 'AFWCompactSceneTrial.h', 'AFWCompactManifestTests.cpp'}


def configure():
    owned.BASE = BASE
    _configure()
    owned.capture.VERSION = 269
    owned.capture.verify = verify


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR / 'selected-eye-report.json')['complete']
    job = read(PRIOR / 'scene-job.json')
    job.update(finishedPlayerGeometry=True,
        candidateDefinition='V269 private single-eye world warp plus retained local-player positions from the same private material draws; no extra material render')
    write(BASE / 'scene-job.json', job)
    for name in ('known-programs.json', 'capture.request'):
        shutil.copyfile(PRIOR / name, BASE / name)
    return job


def tests():
    configure(); prepare()
    for source, target in ((PRIOR / 'candidate-inputs.json', 'saved-inputs.json'),
                           (BASE.parent / 'v267-owned-warp/small-inputs.json', 'small-inputs.json')):
        fixture = read(source)
        fixture['programs'] = read(PRIOR / 'scene-job.json')['finishedWarpPrograms']
        write(BASE / target, fixture)
    shutil.copyfile(BASE.parent / 'v267-owned-warp/utility-failure-fixture.json', BASE / 'utility-failure-fixture.json')
    REGRESSION.mkdir(exist_ok=True)
    def prep_regression():
        job = prepare(); write(REGRESSION / 'scene-job.json', job)
        for name in ('known-programs.json', 'capture.request'):
            shutil.copyfile(BASE / name, REGRESSION / name)
        return job
    shutil.copytree(BASE.parent / 'v253-burley-coordinates/lighting-overlay', REGRESSION / 'lighting-overlay', dirs_exist_ok=True)
    owned.regression.BASE = REGRESSION
    owned.regression.prepare = prep_regression
    owned.regression.tests()
    owned.finish_tests()
    with (BASE / 'geometry-build.txt').open('w') as log:
        subprocess.run(['cmake', '--build', str(INPUT / 'build/vs'), '--config', 'Release', '--target',
            'OCUAFWFinishedGeometryTests', 'OCUAFWGeometryStreamTests', '--parallel', '4'], check=True, stdout=log, stderr=subprocess.STDOUT)
    results=[]
    for device in ('hardware', 'warp'):
        for exe, args, label in (
            ('OCUAFWFinishedGeometryTests.exe', [BASE / f'geometry-{device}'], 'geometry'),
            ('OCUAFWGeometryStreamTests.exe', [], 'stream')):
            output = BASE / f'{label}-{device}.txt'
            with output.open('w') as log:
                subprocess.run([str(INPUT / 'build/vs/Release' / exe), device, *map(str,args)], check=True, stdout=log, stderr=subprocess.STDOUT)
            results.append(dict(binary=exe, binarySHA256=sha(INPUT / 'build/vs/Release' / exe), output=str(output), sha256=sha(output)))
        proof = read(BASE / f'geometry-{device}/result.json')
        assert all(proof[k] for k in ('passed', 'deferredSnapshots', 'renderedColorUnchanged', 'liveAncestry')) and proof['debugWarnings']==0
    write(BASE / 'geometry-tests.json', dict(passed=True, commands=results))
    with (BASE/'geometry-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_retained_player.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify():
    configure(); job=prepare()
    previous=read(PRIOR / 'scene-job.json');allowed={'candidateDefinition','finishedPlayerGeometry'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in previous.items() if k not in allowed}
    assert (job['width'],job['height'])==(7294,3647) and job['finishedPlayerGeometry'] is True
    old=read(PRIOR / 'verification.json')
    receipt=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else {}
    if receipt.get('status')=='deployed':
        for item in receipt['originals']:
            assert sha(Path(item['backup']))==item['sha256']
            assert sha(Path(item['path']))==(receipt['candidateInputSHA256'] if Path(item['path']).suffix=='.dll' else receipt['testIniSHA256'])
        assert sha(owned.MARKER)==sha(BASE/'scene-job.json')
    else: baseline()
    installed_sources();assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==owned.capture.ORIGINAL_CS
    sources=[]
    for item in old['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        source=Path(item['path'])
        if source.name not in CHANGED: assert sha(source)==item['sha256'],str(source)
        sources.append(source)
    assets={a['path']:a for a in old['assets']+old['reusedAssets']}
    for item in assets.values(): assert sha(Path(item['path']))==item['sha256'],item['path']
    ids=read(REGRESSION/'tested-binaries.json')
    assert ids=={name:sha(INPUT/'build/vs/Release'/name) for name in ids}
    core=read(REGRESSION/'test-commands.json');assert len(core)==46
    for command in core:
        result=read(REGRESSION/f"{command['label']}-{command['device']}.json")
        assert result.get('passed',True) and result.get('debugWarnings',0)==0
    local=[REGRESSION/'tested-binaries.json', REGRESSION/'test-commands.json']
    for manifest in ('boundary-tests.json','warp-tests.json','selected-tests.json','geometry-tests.json'):
        report=read(BASE/manifest);assert report['passed']
        records=report.get('commands',report.get('reports',[]));assert records
        for command in records:
            assert sha(Path(command['output']))==command['sha256']
            if 'binarySHA256' in command:assert sha(INPUT/'build/vs/Release'/command['binary'])==command['binarySHA256']
            local.append(Path(command['output']))
        local.append(BASE/manifest)
    for device in ('hardware','warp'):
        assert read(REGRESSION/f'manifest-{device}.json')['finishedPlayerPolicyTested']
        proof=read(BASE/f'geometry-{device}/result.json')
        assert proof['passed'] and proof['debugWarnings']==0 and proof['renderedColorUnchanged'] and proof['deferredSnapshots']
        local.append(BASE/f'geometry-{device}/result.json')
    assert '\nOK\n' in (BASE/'geometry-collector-tests.txt').read_text()
    local.append(BASE/'geometry-collector-tests.txt')
    local+=list(REGRESSION.glob('*.json'))+[BASE/'scene-job.json',BASE/'known-programs.json',BASE/'capture.request']
    sources += [Path(__file__), Path(__file__).with_name('test_afw_retained_player.py'), INPUT/'src/AFWFinishedFrameGeometry.h', INPUT/'src/AFWGeometryStream.h', INPUT/'tests/AFWGeometryStreamTests.cpp', INPUT/'tests/AFWFinishedGeometryTests.cpp', INPUT/'tests/AFWCompactManifestTests.cpp']
    snapshot=BASE/'source-snapshots';snapshot.mkdir(exist_ok=True);files=[]
    for source in sorted(set(sources)):
        copy=snapshot/source.name;shutil.copyfile(source,copy);files.append(dict(path=str(source),snapshot=str(copy),sha256=sha(source)))
    write(BASE/'verification.json',dict(passed=True,baseline=old['baseline'],sourceFiles=files,
        assets=[dict(path=str(p),sha256=sha(p)) for p in set(local)],reusedAssets=list(assets.values()),
        candidateInputSHA256=ids['OpenCompositeInput.dll'],jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))
    print('V269 verified: selected-eye player geometry, original rendering preserved, complete rendering regression.')


def geometry_evidence(rows):
    import numpy as np
    frames=[r for _,r in rows if r.get('event')=='finished_player_geometry']
    files=[(run,r) for run,r in rows if r.get('event')=='finished_player_geometry_files']
    ends=[r for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    sources={r['frame']:r for _,r in rows if r.get('event')=='finished_frame_output'}
    complete=len(frames)==4 and len(files)==2 and len(ends)==4
    reports=[]
    for index,row in enumerate(frames):
        valid=row.get('source')=='selected_private_material_draw' and row.get('nativePartnerInputs')==row.get('additionalMaterialDraws')==0
        valid &= row.get('stride')==32 and row.get('eye')==index%2 and row.get('frame')==ends[index]['frame'] if index<len(ends) else False
        source=sources.get(row.get('frame'),{})
        valid &= bool(source) and all(row.get(k)==source.get(k) for k in ('eye','generation','width','height'))
        valid &= row.get('filesPending')==(index>=2)
        draws=row.get('draws',[]);count=0
        for draw in draws:
            valid &= draw.get('eye')==row['eye'] and draw.get('first')==count and draw.get('count',0)>0 and draw['count']%3==0
            count+=draw.get('count',0)
        valid &= count==row.get('vertices') and count>0
        if row.get('filesPending'):
            matching=[(run,r) for run,r in files if r.get('frame')==row['frame']]
            valid &= len(matching)==1
            if matching:
                run,saved=matching[0];path=BASE/'runtime'/run/'player-geometry'/saved['file']
                valid &= saved.get('eye')==row['eye'] and saved.get('generation')==row.get('generation') and bool(ends) and saved.get('afterCaptureFrame')==ends[-1]['frame']
                valid &= path.is_file() and path.stat().st_size==count*32 and sha(path)==saved.get('sha256')
                if path.is_file() and path.stat().st_size==count*32:
                    values=np.fromfile(path,dtype='<f4').reshape(-1,8)
                    valid &= bool(np.all(np.isfinite(values)))
        reports.append(dict(frame=row['frame'],eye=row['eye'],draws=len(draws),vertices=count,verified=bool(valid)))
        complete &= valid
    return dict(complete=bool(complete),frames=reports)


def collect():
    configure();owned.capture.collect();execution=read(BASE/'execution-report.json')
    rows=[(path.parent.name,json.loads(line)) for path in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in path.open()]
    deferred=owned.merge_deferred_files(rows)
    result=owned.analyze(rows,bool(execution['runs']) and all(r['sampledPhasesComplete'] for r in execution['runs']))
    result['deferredFilesComplete']=deferred;result['complete'] &= deferred
    result['outputFiles']=owned.analyze_files(result.get('finishedOutputs',[]));result['warpFiles']=owned.analyze_warp_files(rows)
    for name in ('outputFiles','warpFiles'):result['complete'] &= len(result[name])==2 and all(r['verified'] for r in result[name])
    result['playerGeometry']=geometry_evidence(rows);result['complete'] &= result['playerGeometry']['complete']
    write(BASE/'selected-eye-report.json',result);print('V269 player geometry capture:',result['complete'])


def deploy():
    configure();assert not owned.MARKER.exists();owned.capture.deploy()
    receipt=read(BASE/'deployment.json');receipt['created'].append(str(owned.MARKER))
    receipt.update(offscreenCompactScene=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',receipt);shutil.copyfile(BASE/'scene-job.json',owned.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(owned.MARKER)==sha(BASE/'scene-job.json');print('V269 armed; Skyrim was not launched.')


def restore():configure();owned.capture.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
