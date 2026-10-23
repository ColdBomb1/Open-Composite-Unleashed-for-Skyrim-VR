"""Stage/collect a bounded Input-owned native execution census; never launch Skyrim.

The CS DLL, source shaders and backend remain original. Native AFW/DLSS-off
settings are temporary observation settings, not a compact-pipeline solution.
Original INI and Input contents are restored from an exact deployment receipt.
"""
import argparse
from collections import Counter
from datetime import datetime
import json
import hashlib
from pathlib import Path
import re
import shutil
import subprocess

from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha
from afw_execution_records import command_state

VERSION = 150
ARTIFACT = ROOT / f'OpenCompositeSkyrimVR/tests/artifacts/v{VERSION}-native-execution'
SEED_ARTIFACT = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v135-native-execution/runtime'
CATALOG = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v132-native-catalog/20261002-175833-526307/runtime/catalog-110604-1790982775685.jsonl'
ORIGINAL_CS = '6be2086755ae69390fd956da1cc69719be481560294c8ce99885547a691a40c9'
INPUT_LINK = Path('C:/Users/JLWel/AppData/Roaming/Vortex/skyrimvr/mods/OpenCompositeInput/SKSE/Plugins/OpenCompositeInput.dll')


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def stopped():
    process = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq SkyrimVR.exe', '/FO', 'CSV', '/NH'],
                             check=True, capture_output=True, text=True)
    assert '"SkyrimVR.exe"' not in process.stdout, 'Skyrim must be stopped before deployment/restoration'


def known_programs():
    assert sha(CATALOG) == '9d349c48bd3d8534e77068db277c1789687e0083639f6dc4b31d15b3a63d86bf'
    known, bytecodes = {}, {}
    with CATALOG.open(encoding='utf-8') as stream:
        for line in stream:
            record = json.loads(line)
            if record['event'] != 'shader_recipe':
                continue
            recipe = record['recipe']
            known.setdefault(record['nativeSHA256'], []).append(dict(
                ordinal=record['ordinal'], path=recipe['path'], profile=recipe['profile']))
            path = (CATALOG.parent / record['bytecodeFile']).resolve()
            assert sha(path) == record['nativeSHA256'], path
            bytecodes[record['nativeSHA256']] = str(path)
    assert len(known) == 1629
    # Reuse original engine bytecode from the failed startup-only census. This
    # is code provenance, never executed-work/compact-readiness evidence.
    for path in sorted(SEED_ARTIFACT.glob('*/unknown-dxbc/*.dxbc')):
        assert sha(path) == path.stem, path
        bytecodes.setdefault(path.stem, str(path.resolve()))
    for path in sorted((ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v136-native-execution/runtime').glob('*/unknown-dxbc/*.dxbc')):
        assert sha(path) == path.stem, path
        bytecodes.setdefault(path.stem, str(path.resolve()))
    if VERSION >= 138:
        for path in sorted((ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v137-native-execution/runtime').glob('*/unknown-dxbc/*.dxbc')):
            assert sha(path) == path.stem, path
            bytecodes.setdefault(path.stem, str(path.resolve()))
    if VERSION >= 139:
        for path in sorted((ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v138-native-execution/runtime').glob('*/unknown-dxbc/*.dxbc')):
            assert sha(path) == path.stem, path
            bytecodes.setdefault(path.stem, str(path.resolve()))
    return dict(schema=2, knownPrograms=known, bytecodeFiles=bytecodes)


def verify():
    ARTIFACT.mkdir(exist_ok=True)
    original = baseline()
    sources = installed_sources()
    assert sha(GAME / 'Data/SKSE/Plugins/CommunityShaders.dll') == ORIGINAL_CS
    domains = None
    if VERSION >= 150:
        from verify_afw_provider_creation import validate_receipt
        domains = validate_receipt()
    elif VERSION >= 148:
        from verify_afw_owned_pipeline import validate_receipt
        domains = validate_receipt()
    elif VERSION >= 146:
        from verify_afw_compact_pipeline import validate_receipt
        domains = validate_receipt()
    elif VERSION >= 143:
        from verify_afw_command_constants import validate_receipt
        domains = validate_receipt()
    elif VERSION >= 141:
        from verify_afw_capture_activation import validate_receipt
        domains = validate_receipt()
    elif VERSION >= 140:
        from verify_afw_world_camera_domains import validate_receipt
        domains = validate_receipt()
    elif VERSION >= 139:
        from verify_afw_live_upload_domains import validate_receipt
        domains = validate_receipt()
    elif VERSION >= 138:
        from verify_afw_native_execution_domains import validate_receipt
        domains = validate_receipt()
    devices = []
    ownership_devices = []
    creation_devices = []
    for device in ('hardware', 'warp'):
        result = json.loads((ARTIFACT / f'{device}.json').read_text(encoding='utf-8'))
        assert result['passed'] and result['device'] == device
        assert result['pixelsUnchanged'] == 663 and result['commands'] == 4 and result['debugWarnings'] == 0
        for key in ('constantRangesPreserved', 'mipOutputRecorded', 'directAndIndirectObserved',
                    'unknownCreationExplicit', 'nonNativePolicyRejectedWithoutChangingPixels',
                    'startupBudgetBounded', 'unusedCreationsNotRecorded', 'archivedCodeVerifiedWhenBound', 'missingCodeExplicit',
                    'renderThreadHandoffPreserved', 'nativePhaseIndependentOfAFWReadiness'):
            assert result[key] is True, key
        assert result['startupWindowUniqueCodes'] == 8193 and result['startupCreations'] == 35
        assert result['handoffWorldFrames'] == 6 and result['handoffMenuFrames'] == 4
        assert result['handoffPixelsUnchanged'] == 3536
        if VERSION >= 141:
            assert result['observerActivationRaceCovered'] and result['startupConstantUploadsRetained']
            assert result['earlyDrawPixelsUnchanged'] == 221 and result['failedInstallRejected'] == 3
        assert result['wholePipelineReady'] is False and result['performanceMeasured'] is False
        devices.append(result)
        if VERSION >= 146:
            from afw_native_targets import analyze
            ownership_path = ARTIFACT / f'ownership-{device}.json'
            ownership = json.loads(ownership_path.read_text(encoding='utf-8'))
            assert ownership['passed'] and ownership['device'] == device
            assert ownership['pixelsUnchanged'] == 10282 and ownership['commands'] == ownership['targetSnapshots'] == 4
            assert ownership['debugWarnings'] == 0
            for key in ('sameSizeResourcesDistinguished', 'aliasIDsPreserved', 'rootReplacementInvalidatesEpoch',
                        'badSlotRejected', 'startupLoadingExcluded'):
                assert ownership[key], key
            assert not ownership['wholePipelineReady'] and not ownership['performanceMeasured']
            capture = Path(ownership['capture'])/'execution.jsonl'
            joined = analyze([json.loads(line) for line in capture.read_text(encoding='utf-8').splitlines()])
            assert joined['closedCommands'] == 4 and len(joined['closedFrames']) == 4
            assert joined['excludedOpenFrameCommands'] == 0
            assert {(r['kind'], r['target']) for r in joined['targetUses']} == {(0, 1), (0, 2)}
            ownership_devices.append(dict(device=device, report=str(ownership_path), sha256=sha(ownership_path),
                capture=str(capture), captureSHA256=sha(capture)))
            if VERSION >= 148:
                from afw_resource_creations import analyze_creations
                creation = json.loads((ARTIFACT/f'creation-{device}.json').read_text())
                assert creation['passed'] and creation['pixelsUnchanged']==703 and creation['retained']==(8 if VERSION>=150 else 5)
                assert creation['rejected']==0 and creation['debugWarnings']==0 and creation['hookEntries']==(4 if VERSION>=150 else 2)
                if VERSION>=150:
                    assert all(creation[k] for k in ('copyOnlyCachePreserved','initializedAssetsExcluded','device3DescriptorsAndPixelsPreserved'))
                assert all(creation[k] for k in ('requestedAndActualMipCountsSeparate','sameSizeOriginsDistinct','unknownOriginsExplicit','bufferAnd3DProvenance'))
                assert ownership['allocationOrigins']==3
                origins=analyze_creations([json.loads(line) for line in capture.read_text(encoding='utf-8').splitlines()])
                assert origins['creationLinkedOutputs']==1 and origins['completeOutputProvenance']
                creation_devices.append(creation)
    known = known_programs()
    write(ARTIFACT / 'known-programs.json', known)
    snapshots = ARTIFACT / 'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    files = [INPUT / 'src/AFWNativeExecutionCapture.h', INPUT / 'src/AFWEngineEye.h', INPUT / 'src/Main.cpp',
             INPUT / 'tests/AFWNativeExecutionTests.cpp', INPUT / 'CMakeLists.txt', Path(__file__)]
    if VERSION >= 138:
        files += [INPUT / ('src/' + name) for name in ('AFWShaderDeclarations.h', 'AFWNativeResourceObserver.h',
                  'AFWCompactConstantDomain.h', 'AFWCompactWorkDomain.h')]
    if VERSION >= 146:
        files += [INPUT/'src/AFWNativeTargetWitness.h', INPUT/'tests/AFWNativeTargetWitnessTests.cpp',
                  Path(__file__).with_name('afw_native_targets.py'), Path(__file__).with_name('test_afw_native_targets.py')]
    if VERSION >= 148:
        files += [INPUT/'src/AFWResourceCreationWitness.h',INPUT/'tests/AFWResourceCreationTests.cpp',
                  Path(__file__).with_name('afw_resource_creations.py')]
    if VERSION >= 150:
        files += [Path(__file__).with_name('test_afw_resource_creations.py')]
    receipts = []
    for path in files:
        target = snapshots / path.name
        shutil.copyfile(path, target)
        receipts.append(dict(path=str(path), sha256=sha(path), snapshot=str(target)))
    receipt = dict(verified=datetime.now().isoformat(), baseline=original['files'], sourceCount=len(sources),
                   csSHA256=ORIGINAL_CS, devices=devices, sourceFiles=receipts, knownPrograms=len(known['knownPrograms']),
                   candidateInputSHA256=sha(INPUT / 'build/vs/Release/OpenCompositeInput.dll'),
                   archivedBytecodes=len(known['bytecodeFiles']),
                   offlineExecutionDomains=domains, nativeTargetOwnershipFixtures=ownership_devices,
                   allocationCreationFixtures=creation_devices,
                   wholePipelineReady=False, performanceMeasured=False, gameLaunched=False)
    write(ARTIFACT / 'verification.json', receipt)
    print(json.dumps(dict(passed=True, devices=2, knownPrograms=len(known['knownPrograms']),
                          archivedBytecodes=len(known['bytecodeFiles']), sourceCount=len(sources),
                          wholePipelineReady=False, performanceMeasured=False)))


def deploy():
    stopped()
    verify()
    receipt_path = ARTIFACT / 'deployment.json'
    assert not receipt_path.exists(), 'Use the existing deployment receipt instead of staging twice'
    assert not (GAME / 'NativePipelineCapture.request').exists()
    assert not (GAME / 'NativePipelineCapture.known.json').exists()
    # Other capture/finished-eye markers must not compete with this owner.
    assert not list(GAME.glob('*.request')), 'Another immutable test marker is armed'
    originals = []
    for relative in ('opencomposite.ini', 'Data/SKSE/Plugins/OpenCompositeInput.dll'):
        path = GAME / relative
        backup = ARTIFACT / ('original-' + path.name)
        shutil.copyfile(path, backup)
        originals.append(dict(path=str(path), backup=str(backup), sha256=sha(path)))
    assert sha(INPUT_LINK) == sha(GAME / 'Data/SKSE/Plugins/OpenCompositeInput.dll')
    assert (INPUT_LINK.stat().st_dev, INPUT_LINK.stat().st_ino) == (
        (GAME / 'Data/SKSE/Plugins/OpenCompositeInput.dll').stat().st_dev,
        (GAME / 'Data/SKSE/Plugins/OpenCompositeInput.dll').stat().st_ino)
    ini_path = GAME / 'opencomposite.ini'
    ini = ini_path.read_bytes()
    for key in (b'afwEnabled', b'dlssEnabled'):
        ini, count = re.subn(rb'(?m)^(' + key + rb'\s*=\s*)true(?=\r?$)', rb'\1false', ini)
        assert count == 1, f'Unexpected baseline setting {key!r}'
    intended = dict(originals=originals, status='prepared', gameLaunched=False,
                    candidateInputSHA256=sha(INPUT / 'build/vs/Release/OpenCompositeInput.dll'),
                    captureRoot=str(GAME / 'NativePipelineCapture'), nativeObservation=True,
                    resolutionAndFOVOverrides=False, providerDLLChanged=False,
                    nativeTargetOwnership=VERSION >= 146, shortPhasePairs=VERSION >= 146,
                    allocationCreationWitness=VERSION >= 148,
                    testIniSHA256=hashlib.sha256(ini).hexdigest(),
                    preexistingRuns=[p.name for p in (GAME / 'NativePipelineCapture').glob('*') if p.is_dir()],
                    created=[str(GAME / 'NativePipelineCapture.request'), str(GAME / 'NativePipelineCapture.known.json')])
    write(receipt_path, intended)  # Recovery receipt exists before any installed mutation.
    shutil.copyfile(INPUT / 'build/vs/Release/OpenCompositeInput.dll', GAME / 'Data/SKSE/Plugins/OpenCompositeInput.dll')
    ini_path.write_bytes(ini)
    shutil.copyfile(ARTIFACT / 'known-programs.json', GAME / 'NativePipelineCapture.known.json')
    policy = 'native-allocation-ownership-v2' if VERSION >= 150 else 'native-allocation-ownership-v1' if VERSION >= 148 else 'native-target-ownership-v1' if VERSION >= 146 else f'V{VERSION} native execution metadata census'
    (GAME / 'NativePipelineCapture.request').write_text(policy+'\n', encoding='ascii')
    assert sha(GAME / 'Data/SKSE/Plugins/OpenCompositeInput.dll') == intended['candidateInputSHA256'] == sha(INPUT_LINK)
    assert sha(GAME / 'Data/SKSE/Plugins/CommunityShaders.dll') == ORIGINAL_CS
    installed_sources()
    intended['status'] = 'deployed'
    intended['testIniSHA256'] = sha(ini_path)
    write(receipt_path, intended)
    print(json.dumps(dict(staged=f'V{VERSION}', originalCS=True, nativeObservation=True, gameLaunched=False)))


def collect():
    stopped()
    destination = ARTIFACT / 'runtime'
    destination.mkdir(exist_ok=True)
    runs = []
    receipt = json.loads((ARTIFACT / 'deployment.json').read_text(encoding='utf-8'))
    previous = set(receipt.get('preexistingRuns', []))
    for directory in sorted((GAME / 'NativePipelineCapture').iterdir()):
        if not directory.is_dir() or directory.name in previous:
            continue
        output = destination / directory.name
        shutil.copytree(directory, output, dirs_exist_ok=True)
        records, parse_errors = [], []
        with (output / 'execution.jsonl').open(encoding='utf-8') as stream:
            for number, line in enumerate(stream, 1):
                try:
                    records.append(json.loads(line))
                except json.JSONDecodeError as error:
                    parse_errors.append(dict(line=number, error=str(error)))
                    break  # Preserve raw data; truncated/corrupt evidence is not qualified.
        summary = next((r for r in reversed(records) if r['event'] == 'summary'), None)
        stages = Counter()
        states = {r['id']: r for r in records if r['event'] == 'state'}
        shaders = {r['sha256']: r for r in records if r['event'] == 'shader'}
        for row in records:
            if row['event'] != 'command':
                continue
            state = states[row['state']]
            for stage in ('vs', 'ps', 'cs', 'gs', 'hs', 'ds'):
                if isinstance(state.get(stage), dict) and 'sha256' in state[stage]:
                    stages[(stage, state[stage]['sha256'])] += 1
        executed = [dict(stage=stage, sha256=code, commands=count, known=shaders.get(code, {}).get('known'),
                         metadataAvailable=code in shaders,
                         catalog=shaders.get(code, {}).get('catalog')) for (stage, code), count in stages.items()]
        binary_errors = []
        binary_files = []
        for folder, suffix, limit in (('unknown-dxbc', '.dxbc', 16*1024*1024), ('cpu-constants', '.bin', 65536)):
            for path in sorted((output / folder).glob('*' + suffix)):
                if not re.fullmatch(r'[0-9a-f]{64}', path.stem) or not 0 < path.stat().st_size <= limit or sha(path) != path.stem:
                    binary_errors.append(dict(path=str(path), reason='code_or_cpu_data_identity'))
                else:
                    binary_files.append(dict(path=str(path), sha256=path.stem, bytes=path.stat().st_size))
        checked_cpu = set()
        for command in (r for r in records if r['event'] == 'command'):
            try:
                command_state(states, command)
            except (AssertionError, KeyError, TypeError) as error:
                binary_errors.append(dict(reason='command_constant_binding_mismatch', order=command.get('order'), detail=str(error)))
        cpu_contents = [r.get('cpuArguments', {}) for r in records if r['event'] == 'command']
        cpu_contents += [s['cpuContents'] for r in records if r['event'] == 'command' for s in r.get('constantSamples', [])]
        for state in states.values():
            for stage in ('vs', 'ps', 'cs', 'gs', 'hs', 'ds'):
                for binding in (state.get(stage) or {}).get('bindings', []):
                    cpu_contents.append(binding.get('cpuContents', {}))
        for content in cpu_contents:
            if not content.get('available'):
                continue
            code = content.get('sha256', '')
            if not re.fullmatch(r'[0-9a-f]{64}', code):
                binary_errors.append(dict(reason='cpu_reference_identity'))
                continue
            path = output / 'cpu-constants' / (code + '.bin')
            key = (code, content.get('bytes'))
            if key not in checked_cpu:
                if not path.exists() or path.stat().st_size != content.get('bytes') or sha(path) != code:
                    binary_errors.append(dict(path=str(path), reason='missing_or_changed_cpu_reference'))
                checked_cpu.add(key)
        begins = {(r['phase'], r['frame']): r for r in records if r['event'] == 'frame_begin'}
        ends = {(r['phase'], r['frame']): r for r in records if r['event'] == 'frame_end'}
        commands_by_frame, operations_by_frame = Counter(), Counter()
        for row in records:
            if row['event'] == 'command':
                commands_by_frame[row['phase'], row['frame']] += 1
            if row['event'] == 'resource_operation':
                operations_by_frame[row['phase'], row['frame']] += 1
        closed = set(begins) == set(ends) and all(
            row['commands'] == commands_by_frame[key] and
            ('resourceOperations' not in row or row['resourceOperations'] == operations_by_frame[key])
            for key, row in ends.items())
        ownership, ownership_errors = None, []
        if VERSION >= 146:
            from afw_native_targets import analyze
            try:
                ownership = analyze(records, allow_offscreen_compact=receipt.get('offscreenCompactScene', False))
            except (AssertionError, KeyError, TypeError, IndexError) as error:
                ownership_errors.append(dict(reason='native_target_join_invalid', detail=str(error)))
        required_world, required_menu = (2, 2) if VERSION >= 146 else (6, 4)
        complete = bool(summary and summary['reason'] == 'complete' and not summary['failed'] and
                        summary['phaseFrames'][3] >= required_world and summary['phaseFrames'][4] >= required_menu and
                        closed and not parse_errors and not binary_errors)
        if VERSION >= 146:
            complete = complete and ownership is not None and not ownership_errors
        creations=None
        if VERSION >= 148 and ownership is not None:
            from afw_resource_creations import analyze_creations
            creations=analyze_creations(records,include_texture_transfers=VERSION>=150,
                                       allow_offscreen_compact=receipt.get('offscreenCompactScene',False))
            creations['moduleIdentities']=[dict(path=p,sha256=sha(Path(p))) for p in creations['modules'] if Path(p).is_file()]
        runs.append(dict(path=str(output), summary=summary, executed=executed,
                         events=dict(Counter(r['event'] for r in records)),
                         sampledPhasesComplete=complete, parseErrors=parse_errors,
                         sampledFramesClosed=closed, binaryErrors=binary_errors, binaryFiles=binary_files,
                         nativeTargetOwnership=ownership, nativeTargetOwnershipErrors=ownership_errors,
                         allocationCreationWitness=creations,
                         resourceOperations=dict(Counter(r['operation'] for r in records if r['event'] == 'resource_operation')),
                         coverageQualified=False, performanceMeasured=False))
    log = Path('C:/Users/JLWel/Documents/My Games/Skyrim VR/SKSE/OpenCompositeInput.log')
    if log.exists() and log.stat().st_size <= 4*1024*1024:
        shutil.copyfile(log, destination / 'OpenCompositeInput.log')
    write(ARTIFACT / 'execution-report.json', dict(runs=runs, wholePipelineReady=False, performanceMeasured=False))
    print(json.dumps(dict(runs=len(runs), summaries=[r['summary'] for r in runs])))


def restore():
    stopped()
    path = ARTIFACT / 'deployment.json'
    receipt = json.loads(path.read_text(encoding='utf-8'))
    for original in receipt['originals']:
        backup, target = Path(original['backup']), Path(original['path'])
        assert sha(backup) == original['sha256']
        allowed = {original['sha256'], receipt['candidateInputSHA256']} if target.suffix == '.dll' else {
            original['sha256'], receipt.get('testIniSHA256')}
        assert sha(target) in allowed, f'Installed file changed after deployment: {target}'
        shutil.copyfile(backup, target)
        assert sha(target) == original['sha256']
    # Archive only the two explicitly created files; no recursive deletion.
    for index, name in enumerate(receipt['created']):
        source = Path(name)
        if source.exists():
            source.replace(ARTIFACT / f'completed-{index}-{source.name}')
    assert sha(INPUT_LINK) == sha(GAME / 'Data/SKSE/Plugins/OpenCompositeInput.dll')
    baseline()
    installed_sources()
    assert sha(GAME / 'Data/SKSE/Plugins/CommunityShaders.dll') == ORIGINAL_CS
    receipt['status'] = 'restored'
    write(path, receipt)
    print(json.dumps(dict(restored=True, originalCS=True)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('verify', 'deploy', 'collect', 'restore'))
    parser.add_argument('--version', type=int, choices=(135, 136, 137, 138, 139, 140, 141, 143, 146, 148, 150), default=150)
    args = parser.parse_args()
    VERSION = args.version
    ARTIFACT = ROOT / f'OpenCompositeSkyrimVR/tests/artifacts/v{VERSION}-native-execution'
    globals()[args.action]()
