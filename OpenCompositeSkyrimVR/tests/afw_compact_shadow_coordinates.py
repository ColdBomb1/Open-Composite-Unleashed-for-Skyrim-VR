"""V161: correct legacy shadow-mask UVs and compact contact-shadow dimensions.

Compare corrected and original compact shaders against the same native draw
and compact depth. No installed CS changes, image submission or timing claim.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_shading_parity as paired
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v161-shadow-coordinates'
ART = BASE.parent
OVERLAY = BASE/'overlay'


def read(path):
    return json.loads(Path(path).read_text())


def sources():
    bank = read(ART/'v145-pipeline-domain/pipeline-job.json')
    OVERLAY.mkdir(parents=True, exist_ok=True)
    shutil.copytree(bank['overlaySource'], OVERLAY, dirs_exist_ok=True)
    native = Path(bank['nativeSource'])
    # The legacy upload remains in native packed units. Convert its horizontal
    # scale and offset when addressing a cropped/owned single-eye image.
    vr = OVERLAY/'Common/VR.hlsli'
    code = vr.read_text()
    anchor = 'namespace Stereo\n{'
    assert code.count(anchor) == 1
    helper = '''
    float2 LegacyScreenUV(float2 pixel, float4 nativeOffset)
    {
#if AFW_COMPACT_DOMAIN
        nativeOffset.xz *= 2.0;
#endif
        return pixel * nativeOffset.xy + nativeOffset.zw;
    }
'''
    vr.write_text(code.replace(anchor, anchor+helper))
    lighting = (native/'Lighting.hlsl').read_text()
    old = 'float2 adjustedShadowUV = baseShadowUV * VPOSOffset.xy + VPOSOffset.zw;'
    assert lighting.count(old) == 1
    (OVERLAY/'Lighting.hlsl').write_text(lighting.replace(old,
        'float2 adjustedShadowUV = Stereo::LegacyScreenUV(baseShadowUV, VPOSOffset);'))
    contact = (native/'LightLimitFix/LightLimitFix.hlsli').read_text()
    old = '#if defined(VR)\n\t\tscreenDim.x *= 0.5;'
    assert contact.count(old) == 1
    contact = contact.replace(old, '#if defined(VR) && !AFW_COMPACT_DOMAIN\n\t\tscreenDim.x *= 0.5;')
    (OVERLAY/'LightLimitFix').mkdir(exist_ok=True)
    (OVERLAY/'LightLimitFix/LightLimitFix.hlsli').write_text(contact)
    census.write(BASE/'overlay-manifest.json', dict(overlayFiles=[
        dict(path=p.relative_to(OVERLAY).as_posix(), sha256=sha(p))
        for p in sorted(OVERLAY.rglob('*')) if p.is_file()]))
    job = read(ART/'v145-pipeline-domain/camera-job.json')
    selected = {x['ps'] for x in read(ART/'v159-mixed-depth/scene-job.json')['cases'][:2]}
    job['requests'] = [r for r in job['requests'] if r['nativeSHA256'] in selected]
    assert {x['nativeSHA256'] for x in job['requests']} == selected
    job['bytecodeOutput'] = str(BASE/'camera-bytecode')
    census.write(BASE/'camera-job.json', job)
    return bank, job


def prepare():
    paired.BASE=BASE;paired.OVERLAY=OVERLAY;paired.sources=sources
    job=paired.prepare()
    job['candidateDefinition']='same compact depth; corrected legacy shadow-mask UV scale and contact-shadow pixel extent'
    census.write(BASE/'scene-job.json',job)
    return job


def compile():
    bank, _ = sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),
        bank['nativeSource'],str(OVERLAY),str(BASE/'camera-job.json'),
        str(BASE/'overlay-manifest.json'),str(BASE/'camera-results.jsonl')],check=True)
    prepare()


def verify():
    # Runtime code and Input binary are identical to the tested V160 build;
    # only shader assets and this offline regression executable changed.
    prior=read(ART/'v160-shading-parity/verification.json')
    assert sha(INPUT/'build/vs/Release/OpenCompositeInput.dll')==prior['candidateInputSHA256']
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name!='CMakeLists.txt':
            assert sha(Path(item['path']))==item['sha256'],item['path']
    reused=[]
    for prefix in ('scene','scene-r32','passive','depth-chain','resource-map'):
        for device in ('hardware','warp'):
            name=f'{prefix}-{device}.json'
            source=ART/'v160-shading-parity'/name
            asset=next(x for x in prior['assets'] if Path(x['path'])==source)
            assert sha(source)==asset['sha256']
            shutil.copyfile(source,BASE/name)
            reused.append(dict(path=str(source),sha256=sha(source)))
    mixed.BASE=BASE;mixed.prepare=prepare
    baseline_check=mixed.baseline
    deployment=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status']=='deployed':
        # Permit re-auditing an armed test without restoring/redeploying it.
        # Every baseline file is still checked: the two intentional changes
        # must match both the deployment and their original backup receipts.
        def armed_baseline():
            originals={x['path']:x for x in deployment['originals']}
            for item in prior['baseline']:
                path=Path(item['path'])
                if str(path) in originals:
                    original=originals[str(path)]
                    assert original['sha256']==item['sha256']==sha(Path(original['backup']))
                    expected=deployment['candidateInputSHA256'] if path.suffix=='.dll' else deployment['testIniSHA256']
                    assert sha(path)==expected
                else:
                    assert sha(path)==item['sha256']
            assert not (GAME/'Data/SKSE/Plugins/AFWTargetDomainAudit.dll').exists()
            return dict(files=prior['baseline'])
        mixed.baseline=armed_baseline
    try:
        mixed.verify()
    finally:
        mixed.baseline=baseline_check
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['shaderVariantComparisonTested']
        probe=read(BASE/f'shadow-uv-{device}.json')
        assert probe['passed'] and probe['debugWarnings']==0
        assert all(r['legacyMismatches']>0 and r['correctedMismatches']==0 and
                   r['legacyContactWidth']==r['expectedContactWidth']*.5 and
                   r['correctedContactWidth']==r['expectedContactWidth'] for r in probe['reports'])
    receipt=read(BASE/'verification.json')
    receipt['unchangedRuntimeChecksReused']=reused
    for p in (Path(__file__),Path(paired.__file__),INPUT/'tests/AFWCompactShadowUVTests.cpp',
              INPUT/'tests/AFWCompactFeatureFixture.h',OVERLAY/'Lighting.hlsl',
              OVERLAY/'Common/VR.hlsli',OVERLAY/'LightLimitFix/LightLimitFix.hlsli',
              Path(census.__file__),Path(__file__).with_name('afw_native_targets.py'),
              Path(__file__).with_name('test_afw_native_targets.py'),
              Path(__file__).with_name('afw_resource_creations.py'),
              Path(__file__).with_name('test_afw_resource_creations.py')):
        dst=BASE/'source-snapshots'/p.name;shutil.copyfile(p,dst)
        receipt['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    job=prepare()
    assets=[BASE/n for n in ('camera-job.json','overlay-manifest.json','camera-results.jsonl',
                            'shadow-uv-hardware.json','shadow-uv-warp.json')]
    assets += [Path(c['path']) for p in job['comparisonPrograms'] for c in p['cameras']]
    receipt['assets'] += [dict(path=str(p),sha256=sha(p)) for p in assets]
    receipt['shaderVariantComparison']=True;receipt['candidateSourceTree']=job['comparisonSourceTree']
    census.write(BASE/'verification.json',receipt)


def configure():
    mixed.BASE=BASE
    census.VERSION=161;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy()
    path=BASE/'deployment.json';r=read(path);r['created'].append(str(mixed.MARKER))
    r.update(offscreenCompactScene=True,shaderVariantComparison=True,connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V161 paired shadow-coordinate test armed. No game launch.')


def collect():
    mixed.BASE=BASE;mixed.configure=configure;mixed.collect()
    path=BASE/'scene-report.json';report=read(path)
    report.update(comparisonMode='shader_variants_same_compact_depth',
        reference='results: original compact shaders; connectedResults: corrected shadow coordinates')
    census.write(path,report)


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('compile','prepare','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
