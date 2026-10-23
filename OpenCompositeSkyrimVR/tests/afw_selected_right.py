"""V261: qualify the full right-eye path using the unchanged V260 binaries."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_selected_water as previous
import afw_native_execution as capture
from afw_compact_mixed_depth import MARKER
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v261-selected-right'
PRIOR=previous.BASE
read=previous.read
write=previous.write


def prepare():
    BASE.mkdir(exist_ok=True)
    proof=read(PRIOR/'selected-eye-report.json')
    assert all(proof[k] for k in ('complete','consecutiveFrames','explicitOwnership','queryCoverage','depthCopyOwnership','waterInputOwnership'))
    assert proof['activeEyeMask']==1 and len(proof['frames'])==4
    job=read(PRIOR/'scene-job.json')
    job.update(executionEyeMask=2,candidateDefinition='V261 full fixed right-eye WORLD pipeline and three private history reuses; unchanged V260 runtime and shaders; native stereo display remains active')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):
        shutil.copyfile(PRIOR/name,BASE/name)
    return job


def analyze(rows,execution_complete):
    rows=list(rows)
    result=previous.analyze(rows,execution_complete,2)
    result.update(previous.query_coverage(rows))
    result.update(previous.depth_copy_ownership(rows,2))
    result.update(previous.water_input_ownership(rows,2))
    result['complete'] &= all(result[k] for k in ('queryCoverage','depthCopyOwnership','waterInputOwnership'))
    return result


def tests():
    import afw_compact_reflection_chain as reflection
    prepare()
    ids=read(PRIOR.parent/'v260-regression/tested-binaries.json')
    assert ids=={name:sha(INPUT/'build/vs/Release'/name) for name in ids}
    commands=[]
    for device in ('hardware','warp'):
        for exe,label,args in (
            ('OCUAFWCompactManifestTests.exe','manifest',[BASE/'scene-job.json',reflection.SHADOW/'scene-job.json']),
            ('OCUAFWCompactHDRTests.exe','hdr',[BASE/'scene-job.json']),
            ('OCUAFWCompactVolumetricTests.exe','volume',[BASE/'scene-job.json'])):
            output=BASE/f'{label}-{device}.json'
            command=[str(INPUT/'build/vs/Release'/exe),device,*map(str,args),str(output)]
            if label!='manifest':command.append('2')
            with output.with_suffix('.txt').open('w') as log:
                subprocess.run(command,check=True,stdout=log,stderr=subprocess.STDOUT)
            result=read(output)
            assert result['passed'] and result['debugWarnings']==0
            if label!='manifest':assert result['activeEyeMask']==2
            commands.append(dict(binary=exe,binarySHA256=ids[exe],device=device,label=label,output=str(output),sha256=sha(output)))
    with (BASE/'collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_selected_right.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    assert ids=={name:sha(INPUT/'build/vs/Release'/name) for name in ids}
    write(BASE/'test-commands.json',commands)
    write(BASE/'tested-binaries.json',ids)


def verify():
    job=prepare();old=read(PRIOR/'verification.json');prior=read(PRIOR/'scene-job.json')
    allowed={'executionEyeMask','candidateDefinition'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in prior.items() if k not in allowed}
    assert job['executionEyeMask']==2 and (job['width'],job['height'])==(7294,3647)
    receipt=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else {}
    if receipt.get('status')=='deployed':
        for item in receipt['originals']:
            assert sha(Path(item['backup']))==item['sha256']
            expected=receipt['candidateInputSHA256'] if Path(item['path']).suffix=='.dll' else receipt['testIniSHA256']
            assert sha(Path(item['path']))==expected
        assert sha(MARKER)==sha(BASE/'scene-job.json')
        assert sha(GAME/'openvr_api.dll')=='8b8e5742147af9087d366df330faca13441e0670de22c7f3be672688c3ead428'
    else:baseline()
    installed_sources();assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==capture.ORIGINAL_CS
    for item in old['sourceFiles']:
        assert sha(Path(item['path']))==sha(Path(item['snapshot']))==item['sha256'],item['path']
    assets={item['path']:item for item in old['assets']+old['reusedAssets']}
    for item in assets.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    ids=read(BASE/'tested-binaries.json')
    assert ids==read(PRIOR.parent/'v260-regression/tested-binaries.json')
    assert ids=={name:sha(INPUT/'build/vs/Release'/name) for name in ids}
    assert ids['OpenCompositeInput.dll']==old['candidateInputSHA256']
    commands=read(BASE/'test-commands.json');assert len(commands)==6
    for command in commands:
        assert sha(INPUT/'build/vs/Release'/command['binary'])==command['binarySHA256']
        assert sha(Path(command['output']))==command['sha256']
        result=read(Path(command['output']));assert result['passed'] and result['debugWarnings']==0
        if command['label']=='manifest':
            assert result['manifestSHA256']==sha(BASE/'scene-job.json') and result['historySequencePolicyTested']
            header=read(BASE/f"manifest-{command['device']}.json.assets/accepted.jsonl")
            assert header['activeEyeMask']==2
        else:assert result['activeEyeMask']==2
    assert 'OK' in (BASE/'collector-tests.txt').read_text()
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True)
    sources=list(old['sourceFiles'])
    for path in (Path(__file__),Path(__file__).with_name('test_afw_selected_right.py')):
        dest=snapshots/path.name;shutil.copyfile(path,dest)
        sources.append(dict(path=str(path),snapshot=str(dest),sha256=sha(path)))
    local=[BASE/name for name in ('scene-job.json','known-programs.json','capture.request','collector-tests.txt','test-commands.json','tested-binaries.json')]
    local += [Path(c['output']) for c in commands]
    local += [BASE/f'manifest-{device}.json.assets/accepted.jsonl' for device in ('hardware','warp')]
    local += [PRIOR/'selected-eye-report.json',PRIOR/'execution-report.json']+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'verification.json',dict(passed=True,baseline=old['baseline'],sourceFiles=sources,
        assets=[dict(path=str(path),sha256=sha(path)) for path in local],reusedAssets=list(assets.values()),
        candidateInputSHA256=ids['OpenCompositeInput.dll'],jobSHA256=sha(BASE/'scene-job.json'),
        reusedFullRegression=str(PRIOR.parent/'v260-regression'),runtimeUnchanged=True,
        wholePipelineReady=False,performanceMeasured=False))
    print('V261 verified: unchanged V260 runtime and full regression; right-eye manifest, HDR, volume and collector checks passed.')


def configure():
    capture.ARTIFACT=BASE;capture.VERSION=261;capture.verify=verify


def deploy():
    configure();assert not MARKER.exists();capture.deploy()
    path=BASE/'deployment.json';receipt=read(path);receipt['created'].append(str(MARKER))
    receipt.update(offscreenCompactScene=True,captureTrigger='world-menu-cycle-v1',connectedFrame=False,performanceMeasured=False)
    write(path,receipt);shutil.copyfile(BASE/'scene-job.json',MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(MARKER)==sha(BASE/'scene-job.json')
    print('V261 right-eye pipeline test armed; Skyrim was not launched.')


def collect():
    configure();capture.collect();execution=read(BASE/'execution-report.json');rows=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows += [(path.parent.name,json.loads(line)) for line in path.open()]
    result=analyze(rows,bool(execution['runs']) and all(run['sampledPhasesComplete'] for run in execution['runs']))
    headers=[row for _,row in rows if row.get('event')=='header'];job=read(BASE/'scene-job.json')
    for name in ('burley','deferred'):
        result[f'applied{name.title()}Cameras']=bool(headers) and all(row.get(f'{name}CoordinateCameras')==job[f'{name}CoordinateProgram']['cameras'] for row in headers)
        result['complete'] &= result[f'applied{name.title()}Cameras']
    write(BASE/'selected-eye-report.json',result)
    print('V261 right-eye pipeline:',result['complete'])


def restore():
    configure();capture.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
