"""V302: remove proved inactive native aliases and qualify both cubemap recipes."""
import argparse
import json
from pathlib import Path
import re

import afw_producer_read_batch as previous
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v302-native-aliases'
# V301's added audit failed; preserve that evidence and use the last fully
# accepted rendering baseline for the inherited comparison fixtures.
PRIOR=BASE.parent/'v300-replacement'
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy
CHANGED={'AFWProducerReadAudit.h','AFWProducerReadAuditTests.cpp','AFWGpuWorkObserver.h',
    'AFWCompactInactiveInputs.h','AFWCompactInactiveInputTests.cpp','AFWNativeCoordinateDepth.h',
    'AFWNativeCoordinateMaterials.h','AFWCompactDepthStream.h','AFWFinishedPairConsumer.h',
    'AFWSelectedCubemap.h','AFWSelectedCubemapTests.cpp','AFWCompactSceneTrial.h'}
FAKE='1fd22f88129db96fa9eff56ac8ce776d7b1e1af5833dc461854a3021a77ca564'
GLOW=['dfac560f6fbfa02d4e07f9af58809f68a61f96204b43c86d6521fca7322e891d',
      'a5ad563ddfc94441d16a3f097c8133fd6e52fe7236e6d1643e09652155236a2a']
CHARACTER=[GLOW[1],'224441eabc2fc0566fb297266926268cee6ea50b6e52431e294b3d01db6c85d7',
    '0a9f91a2ba5456614f4815a9934705a16ecf922fb9ddac2482d178de7ade046a',
    'ce1a9a6032ca7350629a6d692d24d9b826147b84b8897c60dc7d8c2117a16f4e',
    '7d6c80fcb2fddf487584af0379fb0af585b23fdd8df5a7e1b85dc917e8483fd9']

def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v302-regression'
    suite.owned.capture.VERSION=302;suite.owned.capture.verify=verify;suite.CHANGED|=CHANGED

def prepare():
    job=_prepare();cube=read(BASE/'cubemap-fake/hardware.json')
    job['selectedCubemapPrograms']['variants']=[dict(nativeSHA256=cube['nativeSHA256'],programs=cube['programs'])]
    job['pruneInactiveMaterialInputs']=True
    job['candidateDefinition']=('V302 removes native image aliases only for exact reviewed inactive material branches; '
        'supports both shared cubemap update recipes with private selected-eye inputs; '
        'separates tagged diagnostic reads and validates private geometry streams. Native world remains enabled.')
    write(BASE/'scene-job.json',job);return job

def review_aliases():
    from prepare_afw_native_ssr import disassemble,instructions
    from afw_compact_lighting_input_batch import guarded_read
    job=read(BASE.parent/'v301-producer-reads/scene-job.json');results=[]
    for h in set(GLOW+CHARACTER):
        p=next(p for p in job['programs'] if p['original']['sha256']==h)
        path=Path(p['original']['path']);assert sha(path)==h
        ops=instructions(disassemble(path.read_bytes()));proof={}
        if h in GLOW:
            proof['glow']=guarded_read(ops);assert proof['glow']
        if h in CHARACTER:
            calls=[i for i,row in enumerate(ops) if not row.startswith('dcl_') and re.search(r'\bt11\b',row)]
            assert len(calls)==1
            i=calls[0];guard=ops[i-5];m=re.fullmatch(r'if_nz (r\d+)\.([xyzw])',guard);assert m
            reg,lane=m.groups()
            writer=next(row for row in reversed(ops[:i-5]) if (a:=re.match(r'\S+ '+reg+r'\.([xyzw]+),',row)) and lane in a[1])
            a=re.fullmatch(r'and '+reg+r'\.([xyzw]+), cb4\[0\]\.([xyzw]+), l\(([^)]+)\)',writer);assert a
            lanes,swizzle,literals=a.groups();index='xyzw'.index(lane)
            assert lane in lanes and swizzle[index if len(swizzle)>1 else 0]=='y'
            values=[int(v.strip(),0) for v in literals.split(',')]
            assert values[index if len(values)>1 else 0]==1<<22
            proof['characterLight']=dict(read=ops[i],guard=guard,reachingDefinition=writer,descriptorBit=22)
        results.append(dict(nativeSHA256=h,proof=proof))
    write(BASE/'native-alias-review.json',dict(passed=True,contracts=7,programs=results,
        scope='Exact original executables only; runtime descriptor/range proof required before null binding. Active/unknown branches reject.'))

def focused():
    previous.focused();previous.previous.focused()
    for device in ('hardware','warp'):
        suite.private.invoke([INPUT/'build/vs/Release/OCUAFWSelectedCubemapTests.exe',device,previous.previous.SOURCE,BASE/'cubemap-fake','fake'],BASE/f'cubemap-fake-{device}.txt')
    review_aliases()

def test_ui():
    _test_ui();focused();previous.previous.refresh_regression()

def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'pruneInactiveMaterialInputs'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__)]
    kwargs['extra_sources'] += [p for directory in ('src','tests') for p in (INPUT/directory).iterdir() if p.name in CHANGED]
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'native-alias-review.json']+list((BASE/'cubemap-fake').glob('*.json'))+list((BASE/'cubemap-fake').glob('*.bin'))
    return _bridge(**kwargs)

def verify():
    configure()
    for device in ('hardware','warp'):
        cube=read(BASE/f'cubemap-fake/{device}.json');assert cube['passed'] and cube['debugWarnings']==0 and cube['nativeSHA256']==FAKE
        assert len(cube['cases'])==8 and cube['actualReplacementDispatches']==8
        aliases=read(suite.REGRESSION/f'inactive-inputs-{device}.json')
        assert aliases['nativeAliasContracts']==7 and aliases['nativeAliasCases']==49
        assert read(BASE/f'producer-read-{device}.json')['cases']==18
    assert read(BASE/'cubemap-fake/hardware.json')['programs']==read(BASE/'cubemap-fake/warp.json')['programs']
    assert read(BASE/'native-alias-review.json')['passed']
    job=read(BASE/'scene-job.json');assert job['pruneInactiveMaterialInputs'] is True
    assert job['selectedCubemapPrograms']['variants'][0]['nativeSHA256']==FAKE
    _verify()

def collect():
    configure();_collect()
    result=read(BASE/'producer-dependency-result.json')
    print('V302 producer dependency coverage:',result['complete'])
    for r in result['runs']:
        print('Production native read groups:',len(r['residualNativeReads']),
              'diagnostic groups:',len(r['diagnosticNativeReads']),'failures:',r['failures'])

def deploy():
    _deploy();print('V302 armed: inactive native material aliases and both shared-cube recipes. Native world rendering remains enabled.')

chain=previous
while True:
    chain.configure=configure
    if not hasattr(chain,'previous'):break
    chain=chain.previous
chain.prior.configure=configure;chain.prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('tests','resume','focused','verify','deploy','collect','restore'));action=p.parse_args().action
    configure();BASE.mkdir(exist_ok=True)
    if action=='tests':
        focused();owner=previous
        while not hasattr(owner,'water_proof'):owner=owner.previous
        # The proofs execute before the full suite, which also builds this
        # target. Build it first so shared-header edits cannot leave the proof
        # receipts referring to yesterday's executable.
        suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target',
            'OCUAFWFinishedWaterTests','--parallel','4'],BASE/'water-proof-build.txt')
        owner.water_proof.old.tests();owner.water_proof.tests();suite.tests()
    elif action in ('focused','verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
