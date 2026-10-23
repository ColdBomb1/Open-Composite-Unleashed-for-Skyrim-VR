"""Verify and explicitly deploy the CS 1.7.2 native catalog candidate.

Never launches Skyrim. Verification does not touch the installation. Deployment
changes only the CS DLL and the explicit catalog configuration, with a baseline
backup/receipt. Installed HLSL, native cache, Input/backend/INI stay unchanged.
"""
import argparse
from datetime import datetime
import json
from pathlib import Path
import shutil
import subprocess
import sys

from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha, values

CS = Path('C:/Users/JLWel/Documents/GitHub/cs-afw-172')
OLD_CS = Path('C:/Users/JLWel/Documents/GitHub/cs-pl-vr')
VORTEX_DLL = Path('C:/Users/JLWel/AppData/Roaming/Vortex/skyrimvr/mods/cs-1.7.3-PL3.165-AIO-VR_RC59/SKSE/Plugins/CommunityShaders.dll')
INSTALLED_DLL = GAME / 'Data/SKSE/Plugins/CommunityShaders.dll'
CONFIG = GAME / 'Data/SKSE/Plugins/AFWCompactPreflight.json'
CS_BASELINE_SHA = '6be2086755ae69390fd956da1cc69719be481560294c8ce99885547a691a40c9'


def run(args, log, timeout=180):
    process = subprocess.run([str(a) for a in args], text=True, capture_output=True, timeout=timeout)
    log.write_text(process.stdout + process.stderr, encoding='utf-8')
    assert process.returncode == 0, process.stdout + process.stderr
    return process.stdout


def stopped():
    result = subprocess.run(['powershell', '-NoProfile', '-Command',
        'if (Get-Process SkyrimVR -ErrorAction SilentlyContinue) { exit 1 }'], capture_output=True)
    assert result.returncode == 0, 'Exit Skyrim before deployment.'


def verify():
    before_sources, before_baseline = installed_sources(), baseline()
    assert sha(INSTALLED_DLL) == sha(VORTEX_DLL) == CS_BASELINE_SHA and not CONFIG.exists()
    out = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v132-native-catalog' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    out.mkdir(parents=True)
    stage = out / 'staged'
    run([sys.executable, ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py',
         '--shaders', GAME / 'Data/Shaders', '--output', stage], out / 'stage.txt')
    manifest = json.loads((stage / 'shader-domain-manifest.json').read_text())
    assert manifest['nativeFiles'] == before_sources
    runs = []
    catalog_exe = INPUT / 'build/vs/Release/OCUAFWNativeCatalogTests.exe'
    terrain_exe = INPUT / 'build/vs/Release/OCUAFWCompactTerrainTests.exe'
    for device in ('hardware', 'warp'):
        text = run([catalog_exe, out / f'writer-{device}', device], out / f'writer-{device}.txt')
        writer = values(next(line for line in text.splitlines() if line.startswith('NATIVE CATALOG PASS')))
        assert writer['recipes'] == '5' and writer['qualified'] == '3' and writer['bytecodes'] == '3'
        assert writer['cacheOrigins'] == '2' and writer['concurrentDuplicates'] == '8' and writer['gpuDispatches'] == '1'
        assert writer['compactAllocated'] == writer['compactCompilations'] == '0' and writer['noD3DWarnings'] == '1'
        text = run([terrain_exe, stage, device, out / f'cache-{device}'], out / f'terrain-{device}.txt')
        include = values(next(line for line in text.splitlines() if line.startswith('COMPACT WINDOWS SOURCES PASS')))
        assert all(include[key] == '1' for key in ('recipes', 'earlyCapture', 'caseInsensitiveIncludes'))
        assert include['variants'] == '2' and include['warmCompilations'] == include['compactAllocated'] == '0'
        runs.append(dict(device=device, actual172CatalogWriter=writer, olderProducerFrozenIncludeRegression=include))
    dll = CS / 'build/AFW-Catalog/Release/CommunityShaders.dll'
    log = CS / 'build/afw-v132-build.log'
    text = log.read_text(encoding='utf-8-sig')
    assert 'error C' not in text and 'error LNK' not in text and 'CommunityShaders.vcxproj ->' in text
    cache = (CS / 'build/AFW-Catalog/CMakeCache.txt').read_text()
    assert 'AFW_NATIVE_CATALOG_SUPPORT:BOOL=ON' in cache
    for key in ('AUTO_PLUGIN_DEPLOYMENT', 'ZIP_TO_DIST', 'AIO_ZIP_TO_DIST', 'BUILD_SHADER_TESTS'):
        assert f'{key}:BOOL=OFF' in cache
    for path in (log, CS / 'configure-v132.log'):
        shutil.copyfile(path, out / path.name)
    candidate = out / 'CommunityShaders-native-catalog-172.dll'
    shutil.copyfile(dll, candidate)
    shutil.copyfile(INSTALLED_DLL, out / 'CommunityShaders-baseline-172.dll')
    sources = [CS / name for name in ('CMakeLists.txt', 'src/Hooks.cpp', 'src/ShaderCache.cpp', 'src/Utils/D3D.cpp',
                                     'src/AFW/NativeCatalog.h', 'src/AFW/NativeCatalogCore.h', 'src/AFW/NativeCatalog.cpp')]
    sources += [INPUT / 'tests/AFWNativeCatalogTests.cpp', INPUT / 'CMakeLists.txt', INPUT / 'src/AFWCompactShaderBank.h',
                INPUT / 'tests/AFWCompactTerrainTests.cpp', OLD_CS / 'src/AFW/CompactProducer.h', Path(__file__)]
    snapshots = out / 'sources'; snapshots.mkdir()
    receipts = []
    for i, path in enumerate(sources):
        dest = snapshots / f'{i:02}-{path.name}'; shutil.copyfile(path, dest)
        receipts.append(dict(path=str(path), sha256=sha(path), snapshot=str(dest.relative_to(out))))
    output = out / 'runtime'; output.mkdir()
    config = dict(version=132, mode='native_catalog', nativeRoot=str(stage / 'native'),
                  nativeFileCount=len(before_sources), outputRoot=str(output))
    (out / 'AFWCompactPreflight.json').write_text(json.dumps(config, indent=2) + '\n', encoding='utf-8')
    git_base = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=CS, text=True).strip()
    assert git_base.startswith('4ecec677')
    changes = subprocess.check_output(['git', 'diff', '--name-only'], cwd=CS, text=True).splitlines()
    assert set(changes) == {'CMakeLists.txt', 'src/Hooks.cpp', 'src/ShaderCache.cpp', 'src/Utils/D3D.cpp'}
    assert installed_sources() == before_sources and baseline() == before_baseline and sha(INSTALLED_DLL) == CS_BASELINE_SHA
    report = dict(verified=True, version=132, deployed=False, liveReady=False, performanceSavingsMeasured=False,
                  candidate=str(candidate), candidateSHA256=sha(candidate), baselineCSHash=CS_BASELINE_SHA,
                  csVersion='1.7.2', sourceBase=git_base, sourceBaseIdentity='inferred from package build window and shader comparison; not proven binary reproduction',
                  sourceShaderComparison=dict(normalizedEqual=140, installedAFWModified=10, missing=0),
                  sources=receipts, runs=runs, executableSHA256=dict(catalog=sha(catalog_exe), terrain=sha(terrain_exe)),
                  baseline=before_baseline, installedShaderFilesUnchanged=150, readinessMask=0,
                  compactAllocated=False, compactCompilations=0,
                  limitations=['Catalog writer fixture validates shader reflection, persisted DXBC, concurrency, cache origins and unchanged native dispatch.',
                               'Only successful CS replacement/utility creations are recorded. Original engine shader bytecode and full draw/dispatch graph are not fully catalogued.',
                               'Image-space class macro observations are metadata, not qualified compiler recipes.',
                               'Cache-loaded bytecode needs native source reproduction before its original recipe is qualified.',
                               'All seven pipeline readiness domains remain closed; no compact API is exported or activated in this candidate.',
                               'No timing comparison is valid for this instrumentation run; no rendering savings or final AFW ceiling claim.'])
    (out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(verified=True, artifact=str(out), deployed=False, csVersion='1.7.2', liveReady=False)))


def deploy(out):
    stopped()
    report = json.loads((out / 'verification.json').read_text())
    candidate = Path(report['candidate'])
    assert report['verified'] and not report['deployed'] and report['version'] == 132
    assert sha(candidate) == report['candidateSHA256']
    assert sha(INSTALLED_DLL) == sha(VORTEX_DLL) == CS_BASELINE_SHA and not CONFIG.exists()
    before_sources, before_baseline = installed_sources(), baseline()
    for receipt in report['sources']:
        assert sha(Path(receipt['path'])) == receipt['sha256'], f"Source changed after verification: {receipt['path']}"
    backup = out / 'CommunityShaders-baseline-172.dll'; assert sha(backup) == CS_BASELINE_SHA
    targets = [INSTALLED_DLL]
    if not INSTALLED_DLL.samefile(VORTEX_DLL): targets.append(VORTEX_DLL)
    try:
        for path in targets: shutil.copyfile(candidate, path)
        shutil.copyfile(out / 'AFWCompactPreflight.json', CONFIG)
        assert sha(INSTALLED_DLL) == sha(VORTEX_DLL) == report['candidateSHA256']
        assert sha(CONFIG) == sha(out / 'AFWCompactPreflight.json')
        assert installed_sources() == before_sources and baseline() == before_baseline
    except BaseException:
        for path in targets: shutil.copyfile(backup, path)
        # Preserve a config from a failed attempt as a task artifact instead of
        # deleting anything recursively or overwriting unrelated configuration.
        if CONFIG.exists(): CONFIG.rename(out / 'failed-deployment-config.json')
        raise
    receipt = dict(version=132, deployedAt=datetime.now().astimezone().isoformat(),
                   candidateSHA256=report['candidateSHA256'], baselineCSHash=CS_BASELINE_SHA,
                   targets=[str(INSTALLED_DLL), str(VORTEX_DLL)], hardlinked=INSTALLED_DLL.samefile(VORTEX_DLL),
                   config=str(CONFIG), configSHA256=sha(CONFIG), baseline=before_baseline,
                   installedShaderFilesUnchanged=150, gameLaunched=False, compactAllocated=False, readinessMask=0)
    (out / 'deployment.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(receipt))


def restore(out):
    """Restore only the exact deployed candidate, retaining config and run logs."""
    stopped()
    deployment = json.loads((out / 'deployment.json').read_text(encoding='utf-8'))
    backup = out / 'CommunityShaders-baseline-172.dll'
    assert sha(backup) == CS_BASELINE_SHA
    assert sha(INSTALLED_DLL) == sha(VORTEX_DLL) == deployment['candidateSHA256']
    assert sha(CONFIG) == deployment['configSHA256']
    archived_config = out / 'completed-run-config.json'
    assert not archived_config.exists()
    before_sources, before_baseline = installed_sources(), baseline()
    logs = out / 'run-logs'; logs.mkdir(exist_ok=True)
    log_root = Path('C:/Users/JLWel/Documents/My Games/Skyrim VR/SKSE')
    preserved = []
    for path in sorted(log_root.glob('*.log')):
        if path.name.startswith(('CommunityShaders', 'OpenComposite', 'opencomposite', 'OCUnleashed')):
            dest = logs / path.name
            assert not dest.exists()
            shutil.copyfile(path, dest)
            preserved.append(dict(path=str(path), snapshot=str(dest.relative_to(out)), sha256=sha(dest)))
    targets = [INSTALLED_DLL]
    if not INSTALLED_DLL.samefile(VORTEX_DLL): targets.append(VORTEX_DLL)
    for path in targets: shutil.copyfile(backup, path)
    CONFIG.rename(archived_config)
    assert sha(INSTALLED_DLL) == sha(VORTEX_DLL) == CS_BASELINE_SHA
    assert not CONFIG.exists() and sha(archived_config) == deployment['configSHA256']
    assert installed_sources() == before_sources and baseline() == before_baseline
    receipt = dict(restoredAt=datetime.now().astimezone().isoformat(), baselineCSHash=CS_BASELINE_SHA,
                   targets=[str(INSTALLED_DLL), str(VORTEX_DLL)], hardlinked=INSTALLED_DLL.samefile(VORTEX_DLL),
                   archivedConfig=str(archived_config), configSHA256=sha(archived_config),
                   baselineFiles=before_baseline['files'], installedShaderFilesUnchanged=len(before_sources),
                   preservedLogs=preserved, gameLaunched=False, compactAllocated=False, readinessMask=0,
                   userReport='Objects had flashing ghost copies on both sides, apparently opposite-direction copies in the two eyes.',
                   causeEstablished=False)
    (out / 'restoration.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(receipt))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--deploy', type=Path)
    action.add_argument('--restore', type=Path)
    args = parser.parse_args()
    if args.restore: restore(args.restore.resolve())
    elif args.deploy: deploy(args.deploy.resolve())
    else: verify()
