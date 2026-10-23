"""V300: selected-eye shared cubemap replacement and live write/access receipts."""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys
import time

import afw_producer_batch as previous
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v300-replacement'
PRIOR = BASE.parent / 'v299-producer'
SOURCE = BASE.parent / 'v132-native-catalog/20261002-175833-526307/staged/native'
suite = previous.suite
read, write = previous.read, previous.write
_configure, _prepare, _test_ui = previous.configure, previous.prepare, previous.test_ui
_verify, _bridge, _collect, _deploy = previous.verify, previous.verify_bridge, previous.collect, previous.deploy
CHANGED = {'AFWCommandReplacement.h', 'AFWCommandReplacementTests.cpp', 'AFWSelectedCubemap.h', 'AFWSelectedCubemapTests.cpp',
    'AFWReplacementAccess.h', 'AFWReplacementAccessTests.cpp', 'AFWCompactSceneTrial.h', 'AFWNativeExecutionCapture.h',
    'AFWNativeCoordinateMaterials.h', 'AFWNativeCoordinateDepth.h', 'AFWNativeScreenShadows.h', 'AFWCompactDepthStream.h',
    'AFWCompactConnectedCompute.h', 'AFWCompactCopyCompute.h', 'AFWCompactVolumetricBlur.h', 'AFWCompactReflections.h',
    'AFWNativeScreenPass.h', 'AFWScreenAtlasTests.cpp', 'AFWComputeReadObserver.h', 'Main.cpp', 'CMakeLists.txt'}
NATIVE = '9c68dcf864675b3e806504dcd324d9c727720e1bd06e01395581fb7d90f76712'


def configure():
    previous.BASE = BASE; previous.PRIOR = PRIOR; _configure()
    suite.REGRESSION = BASE.parent / 'v300-regression'
    suite.owned.capture.VERSION = 300; suite.owned.capture.verify = verify
    suite.CHANGED |= CHANGED


def prepare():
    job = _prepare()
    cube = read(BASE / 'cubemap/hardware.json')
    job['selectedCubemapPrograms'] = dict(nativeSHA256=cube['nativeSHA256'], programs=cube['programs'])
    job['replacementAccessAudit'] = True
    job['candidateDefinition'] = ('V300 executes the shared dynamic cubemap update once from the selected physical eye and private compact inputs, '
        'suppressing that native dispatch; records live write masks, depth/stencil reads, queries and private write receipts for the remaining chain; '
        'native world rendering retained, not a whole-pipeline performance measurement')
    write(BASE / 'scene-job.json', job)
    return job


def focused():
    suite.private.invoke(['cmake', '--build', INPUT / 'build/vs', '--config', 'Release', '--target',
        'OCUAFWSelectedCubemapTests', 'OCUAFWReplacementAccessTests', 'OCUAFWCommandReplacementTests',
        'OCUAFWNativeExecutionTests', 'OpenCompositeInput', '--parallel', '4'], BASE / 'replacement-build.txt')
    for device in ('hardware', 'warp'):
        suite.private.invoke([INPUT / 'build/vs/Release/OCUAFWSelectedCubemapTests.exe', device, SOURCE, BASE / 'cubemap'], BASE / f'cubemap-{device}.txt')
        for target, name in [('OCUAFWReplacementAccessTests', 'access'), ('OCUAFWCommandReplacementTests', 'replacement')]:
            suite.private.invoke([INPUT / f'build/vs/Release/{target}.exe', device, BASE / f'{name}-{device}.json'], BASE / f'{name}-{device}.txt')
    with (BASE / 'shared-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable, '-m', 'unittest', 'discover', '-s', str(Path(__file__).parent),
            '-p', 'test_afw_shared_consumer_batch.py'], check=True, stdout=log, stderr=subprocess.STDOUT)


def test_ui():
    _test_ui(); focused(); refresh_regression()


def refresh_regression():
    # Rebuild against the final headers, rerunning only binaries that changed
    # after their earlier regression. Never refresh a tested hash without the
    # corresponding execution; capture fixtures need fresh scratch directories.
    folder=suite.REGRESSION; old=read(folder/'tested-binaries.json'); commands=read(folder/'test-commands.json')
    targets=[Path(name).stem for name in old]
    suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target',*targets,'--parallel','4'],BASE/'final-regression-build.txt')
    current={name:sha(INPUT/'build/vs/Release'/name) for name in old}
    changed={name for name in old if old[name]!=current[name]}; executed=[]
    for command in commands:
        if command['binary'] not in changed: continue
        if command['binary'] in ('OCUAFWNativeExecutionTests.exe', 'OCUAFWCommandConstantTests.exe'):
            p=Path(command['args'][0]); command['args'][0]=str(p.with_name(p.name+'-final-'+str(time.time_ns())))
        args=list(map(str,[INPUT/'build/vs/Release'/command['binary'],command['device'],*command['args']]))
        suite.private.invoke(args,folder/f"{command['label']}-{command['device']}.txt")
        result=read(folder/f"{command['label']}-{command['device']}.json")
        assert result.get('passed',True) and result.get('debugWarnings',0)==0
        executed.append(dict(command=args,binarySHA256=current[command['binary']],exitCode=0))
    assert changed-{'OpenCompositeInput.dll'} <= {c['binary'] for c in commands}
    write(folder/'test-commands.json',commands);write(folder/'tested-binaries.json',current)
    write(BASE/'final-regression-refresh.json',dict(changed=sorted(changed),executed=executed,passed=True))


def verify_bridge(**kwargs):
    kwargs['extra_allowed'] = set(kwargs.get('extra_allowed', ())) | {'selectedCubemapPrograms', 'replacementAccessAudit'}
    kwargs['extra_sources'] = list(kwargs.get('extra_sources', ())) + [Path(__file__), Path(__file__).with_name('test_afw_shared_consumer_batch.py')]
    kwargs['extra_sources'] += [p for directory in ('src', 'tests') for p in (INPUT / directory).iterdir() if p.name in CHANGED]
    kwargs['extra_assets'] = list(kwargs.get('extra_assets', ())) + [BASE / 'shared-collector-tests.txt', BASE/'final-regression-refresh.json']
    kwargs['extra_assets'] += [BASE / f'{name}-{device}.json' for device in ('hardware', 'warp') for name in ('access', 'replacement')]
    kwargs['extra_assets'] += list((BASE / 'cubemap').glob('*.json')) + list((BASE / 'cubemap').glob('*.bin'))
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware', 'warp'):
        result = read(BASE / f'cubemap/{device}.json')
        assert result['passed'] and result['debugWarnings'] == 0 and result['nativeSHA256'] == NATIVE
        assert result['actualReplacementDispatches'] == 8 and len(result['cases']) == 8
        for name in ('access', 'replacement'):
            r = read(BASE / f'{name}-{device}.json'); assert r['passed'] and r['debugWarnings'] == 0
    assert read(BASE / 'cubemap/hardware.json')['programs'] == read(BASE / 'cubemap/warp.json')['programs']
    job = read(BASE / 'scene-job.json')
    assert job['replacementAccessAudit'] is True and job['selectedCubemapPrograms']['nativeSHA256'] == NATIVE
    _verify()


def evidence(execution, rows):
    replacements = [r for r in rows if r.get('event') == 'selected_cubemap_replacement']
    access = [r for r in execution if r.get('event') == 'command' and r.get('phase') == 3 and 'replacementAccess' in r]
    groups = Counter()
    for r in access:
        a = r['replacementAccess']
        if not a.get('eligibleWriteReceipt'):
            reason = 'side_effect' if any(a.get(k) for k in ('queryBlocked', 'predicate', 'streamOutput', 'indirect', 'uavCounters')) else 'incomplete_access' if not a.get('completeAccess') else 'uncommitted_or_no_writes'
            groups[(str(r.get('state')), reason)] += 1
    # CS updates this shared cube intermittently (only WORLD2795 in V299's
    # four captured frames). Do not demand a second live eye that its cadence
    # may never select. Both physical-eye variants are independently GPU-tested.
    observed_eyes={r.get('eye') for r in replacements}
    valid = bool(replacements and access) and all(type(e) is int and e in (0,1) for e in observed_eyes)
    valid &= all(r.get('nativeDispatchSuppressed') is True and r.get('privateInputs') is True and r.get('sharedOutputs') is True
                 and len(r.get('inputRevisions', [])) == 2 and all(type(v) is int and v > 0 for v in r['inputRevisions']) for r in replacements)
    valid &= all(valid_access(r['replacementAccess']) for r in access)
    valid &= any(r['replacementAccess'].get('eligibleWriteReceipt') is True for r in access)
    valid &= 0 < sum(r['replacementAccess'].get('nativeCommandSuppressed') is True for r in access) <= len(replacements)
    # Explicitly distinguish a live shared-consumer replacement from the still
    # unmeasured native-world suppression goal. Counters are not GPU savings.
    return dict(complete=bool(valid), replacements=replacements, observedEyes=sorted(e for e in observed_eyes if type(e) is int), auditedCommands=len(access),
        commandsWithPrivateWriteReceipts=sum(r['replacementAccess'].get('eligibleWriteReceipt') is True for r in access),
        remainingGroups=[dict(state=s, reason=why, count=n) for (s, why), n in groups.most_common()],
        nativeWorldSuppressed=False, performanceMeasured=False, wholePipelineReady=False)


def valid_access(a):
    flags=('completeAccess','predicate','streamOutput','queryBlocked','indirect','uavCounters','nativeCommandSuppressed',
           'allImageWritesCommitted','eligibleWriteReceipt','authorizedForReplacement')
    if any(type(a.get(k)) is not bool for k in flags) or a['authorizedForReplacement']: return False
    resources=a.get('resources')
    if not isinstance(resources,list): return False
    ids=set(); writes=[]
    for r in resources:
        if type(r.get('resource')) is not int or r['resource']<=0 or r['resource'] in ids: return False
        ids.add(r['resource'])
        if any(type(r.get(k)) is not bool for k in ('read','write','privateWriteCommitted')): return False
        b,n=r.get('privateBefore'),r.get('privateAfter')
        if not isinstance(b,list) or not isinstance(n,list) or len(b)!=8 or len(n)!=8: return False
        if any(type(v) is not int or v<0 for v in b+n): return False
        committed=r['write'] and any(y>x for x,y in zip(b,n)) and all(y>=x for x,y in zip(b,n))
        if committed!=r['privateWriteCommitted']: return False
        if r['write']: writes.append(committed)
    all_writes=bool(writes) and all(writes)
    eligible=all_writes and a['completeAccess'] and not any(a[k] for k in ('predicate','streamOutput','queryBlocked','indirect','uavCounters'))
    return a['allImageWritesCommitted']==all_writes and a['eligibleWriteReceipt']==eligible


def collect():
    configure(); _collect()
    execution=[]; rows=[]
    for folder in (BASE / 'runtime').iterdir():
        if not folder.is_dir(): continue
        for name, target in [('execution.jsonl', execution), ('compact-scene.jsonl', rows), ('producer-continuation.jsonl', rows)]:
            path = folder / name
            if path.exists(): target.extend(json.loads(line) for line in path.open())
    result = evidence(execution, rows); write(BASE / 'shared-consumer-result.json', result)
    report = read(BASE / 'selected-eye-report.json'); report['sharedConsumerReplacement'] = result; report['complete'] &= result['complete']; write(BASE / 'selected-eye-report.json', report)
    print('V300 shared consumer replacement and write receipts:', result['complete'])


def deploy():
    _deploy(); print('V300 armed: selected-eye shared cubemap replacement plus whole-chain live write/access audit. No whole-pipeline performance claim.')


chain=previous
while True:
    chain.configure=configure
    if not hasattr(chain, 'previous'): break
    chain=chain.previous
chain.prior.configure=configure; chain.prior._verify=verify_bridge
suite.configure=configure; suite.prepare=prepare; suite.test_ui=test_ui

if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__); p.add_argument('action', choices=('tests','resume','focused','verify','deploy','collect','restore')); action=p.parse_args().action
    configure(); BASE.mkdir(exist_ok=True)
    if action == 'tests':
        focused()
        owner=previous
        while not hasattr(owner,'water_proof'): owner=owner.previous
        owner.water_proof.old.tests(); owner.water_proof.tests(); suite.tests()
    elif action in ('focused','verify','deploy','collect'): globals()[action]()
    else: getattr(suite,action)()
