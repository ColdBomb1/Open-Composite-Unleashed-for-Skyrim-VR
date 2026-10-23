"""V160: same-draw shader comparison using the same connected compact depth.

The candidate preserves native noise arithmetic on a virtual packed coordinate;
all textures, draws, camera selection and actual allocations remain compact.
Nothing modifies installed Community Shaders sources or submits trial images.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_mixed_depth as previous
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v160-shading-parity'
ART = BASE.parent
PRIOR = ART/'v159-mixed-depth'
OVERLAY = BASE/'overlay'


def read(path):
    return json.loads(Path(path).read_text())


def sources():
    bank = read(ART/'v145-pipeline-domain/pipeline-job.json')
    OVERLAY.mkdir(parents=True, exist_ok=True)
    shutil.copytree(bank['overlaySource'], OVERLAY, dirs_exist_ok=True)
    path = OVERLAY/'Common/VR.hlsli'
    code = path.read_text()
    start = code.index('\tfloat2 EyeStableNoiseCoord(')
    brace = code.index('{', start)
    end = brace+1
    depth = 1
    while depth:
        depth += (code[end]=='{') - (code[end]=='}')
        end += 1
    body = code[brace+1:end-1]
    candidate = '''
#if AFW_COMPACT_DOMAIN
        // Reconstruct only the noise helper's arithmetic coordinate. This
        // avoids changing stochastic choices through a different UV round
        // trip; no partner image, draw, or texture sampling is involved.
        float2 packedPixel = sbsPixel + float2(AFW_COMPACT_EYE * bufferDim.x, 0);
        float2 packedUV = packedPixel / float2(2 * bufferDim.x, bufferDim.y);
        uint packedEye = packedUV.x >= 0.5 ? 1 : 0;
        packedUV.x = 2 * packedUV.x - packedEye;
        return packedUV * bufferDim;
#else
''' + body + '\n#endif\n\t'
    path.write_text(code[:brace+1]+candidate+code[end-1:])
    manifest = dict(overlayFiles=[dict(path=p.relative_to(OVERLAY).as_posix(),sha256=sha(p))
                                 for p in sorted(OVERLAY.rglob('*')) if p.is_file()])
    census.write(BASE/'overlay-manifest.json',manifest)
    job = read(ART/'v145-pipeline-domain/camera-job.json')
    selected = {x['ps'] for x in read(PRIOR/'scene-job.json')['cases'][:2]}
    job['requests'] = [x for x in job['requests'] if x['nativeSHA256'] in selected]
    assert {x['nativeSHA256'] for x in job['requests']} == selected
    job['bytecodeOutput'] = str(BASE/'camera-bytecode')
    census.write(BASE/'camera-job.json',job)
    return bank, job


def compile():
    bank, job = sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),
                    bank['nativeSource'], str(OVERLAY), str(BASE/'camera-job.json'),
                    str(BASE/'overlay-manifest.json'), str(BASE/'camera-results.jsonl')],check=True)
    prepare()


def prepare():
    bank, camera_job = sources()
    requests = {x['ordinal']:x for x in camera_job['requests']}
    rows = [json.loads(s) for s in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==len(requests) and {x['ordinal'] for x in rows}==set(requests)
    candidates = {}
    for row in rows:
        assert 'error' not in row and row['native']['matched']
        request=requests[row['ordinal']];code=request['nativeSHA256']
        assert row['recipe']==request['recipe'] and row['native']['reproducedSHA256']==code
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in row['variants'])
        hashes=tuple(v['sha256'] for v in row['variants'])
        if code in candidates:assert hashes==tuple(v['sha256'] for v in candidates[code])
        candidates[code]=row['variants']
    job=read(PRIOR/'scene-job.json')
    job['cases']=[x for x in job['cases'] if x['family']!='Lighting.hlsl/terrain-depth']
    job['comparisonPrograms']=[]
    for p in job['programs']:
        code=p['original']['sha256']
        if code in candidates:
            new=dict(p)
            new['cameras']=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in candidates[code]]
            job['comparisonPrograms'].append(new)
    tree={}
    for folder in (Path(bank['nativeSource']),OVERLAY):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    blob=b''
    for name,p in sorted(tree.items()):
        text=name.encode();blob+=struct.pack('<I',len(text))+text+bytes.fromhex(sha(p))
    job['comparisonSourceTree']=hashlib.sha256(blob).hexdigest()
    job['comparisonMode']='shader_variants_same_compact_depth'
    job['referenceDefinition']='V159 compact shaders with connected compact depth'
    job['candidateDefinition']='same depth and geometry; PBR noise helper preserves packed arithmetic'
    census.write(BASE/'scene-job.json',job)
    return job


def verify():
    previous.BASE=BASE
    previous.prepare=prepare
    previous.verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['shaderVariantComparisonTested']
        old=read(BASE/f'noise-{device}.json')
        new=read(BASE/f'noise-candidate-{device}.json')
        assert old['passed'] and new['passed'] and not old['debugWarnings'] and not new['debugWarnings']
        a=[x for x in old['reports'] if not x['packedNoiseArithmetic']]
        b=[x for x in new['reports'] if not x['packedNoiseArithmetic']]
        assert len(a)==len(b)==18
        assert sum(x['decisionDifferences'] for x in b)<sum(x['decisionDifferences'] for x in a)
    receipt=read(BASE/'verification.json')
    for p in (Path(__file__),INPUT/'tests/AFWCompactNoiseTests.cpp',
              INPUT/'tests/AFWCompactFeatureFixture.h',OVERLAY/'Common/VR.hlsli'):
        dst=BASE/'source-snapshots'/p.name;shutil.copyfile(p,dst)
        receipt['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    receipt['shaderVariantComparison']=True
    job=prepare()
    receipt['candidateSourceTree']=job['comparisonSourceTree']
    assets=[BASE/n for n in ('camera-job.json','overlay-manifest.json','camera-results.jsonl')]
    assets += [BASE/f'{prefix}-{device}.json' for prefix in ('noise','noise-candidate') for device in ('hardware','warp')]
    assets += [Path(c['path']) for p in job['comparisonPrograms'] for c in p['cameras']]
    receipt['assets'] += [dict(path=str(p),sha256=sha(p)) for p in assets]
    census.write(BASE/'verification.json',receipt)


def configure():
    previous.BASE=BASE
    census.VERSION=160;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy()
    path=BASE/'deployment.json';r=read(path);r['created'].append(str(previous.MARKER))
    r.update(offscreenCompactScene=True,shaderVariantComparison=True,connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',previous.MARKER)
    assert sha(previous.MARKER)==sha(BASE/'scene-job.json')
    print('V160 paired compact shading test armed. No game launch.')


def collect():
    previous.BASE=BASE
    previous.configure=configure
    previous.collect()
    path=BASE/'scene-report.json';report=read(path)
    report.update(comparisonMode='shader_variants_same_compact_depth',
                  reference='results: original compact shaders; connectedResults: candidate noise arithmetic')
    census.write(path,report)


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('compile','prepare','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
