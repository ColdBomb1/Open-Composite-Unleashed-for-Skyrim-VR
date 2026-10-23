"""Reconcile captured CS mono GPU evidence without editing the installed renderer."""
import argparse
from datetime import datetime
import json
from pathlib import Path
import shutil
import subprocess

from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def excerpt(path, anchor, following=8):
    lines = path.read_text(encoding='utf-8').splitlines()
    index = next(i for i, line in enumerate(lines) if anchor in line)
    return dict(path=str(path), sha256=sha(path), line=index + 1,
                anchor=anchor, excerpt='\n'.join(lines[index:index + following]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('camera', type=Path)
    parser.add_argument('artifact', type=Path)
    parser.add_argument('cs_source', type=Path)
    args = parser.parse_args()
    capture, camera, artifact, cs_source = (p.resolve() for p in
        (args.capture, args.camera, args.artifact, args.cs_source))
    native_baseline, native_sources = baseline(), installed_sources()
    assert not (GAME / 'Data/SKSE/Plugins/AFWCompactPreflight.json').exists()
    assert sha(GAME / 'Data/SKSE/Plugins/CommunityShaders.dll') == '6be2086755ae69390fd956da1cc69719be481560294c8ce99885547a691a40c9'
    stage = camera / 'camera-sources'
    manifest = read(stage / 'shader-domain-manifest.json')
    for domain, key in (('native', 'nativeFiles'), ('overlay', 'overlayFiles')):
        for source in manifest[key]:
            assert sha(stage / domain / source['path']) == source['sha256']
    recipes = read(camera / 'camera-job.json')['requests']
    expected = next(r for r in recipes if r['recipe']['path'] == 'DeferredCompositeCS.hlsl')
    replay = next(json.loads(line) for line in (camera / 'camera-results.jsonl').read_text(encoding='utf-8').splitlines()
                  if json.loads(line)['ordinal'] == expected['ordinal'])
    variants = [v['sha256'] for v in replay['variants']]
    results = []
    for device in ('hardware', 'warp'):
        result = read(artifact / f'{device}.json')
        assert result['passed'] and result['device'] == device
        assert result['nativeSHA256'] == expected['nativeSHA256'] and result['recipe'] == expected['recipe']
        assert result['adaptedSHA256'] == variants
        assert result['globalVRDefineRemovalCompatibleABI'] is False
        assert result['debugWarnings'] == 0 and result['liveReady'] is False
        assert result['gameLaunched'] is False and result['performanceMeasured'] is False
        seen = set()
        for case in result['cases']:
            key = case['eyeWidth'], case['height'], case['physicalEye']
            assert key not in seen
            seen.add(key)
            pixels = case['eyeWidth'] * case['height']
            assert case['nativeCompactWrongMotionPixels'] > pixels / 2
            assert case['adaptedMatchedPixels'] == pixels and case['adaptedMaxMotionError'] < 3e-4
            assert 0 < case['adaptedCompactGroups'] < case['nativePackedGroups']
        assert len(seen) == 6
        assert sum(c['adaptedMatchedPixels'] for c in result['cases']) == result['matchedPixels'] == 36948
        results.append(dict(device=device, sha256=sha(artifact / f'{device}.json'),
                            matchedPixels=result['matchedPixels'], cases=result['cases']))
    source_evidence = [
        excerpt(stage / 'native/Common/VR.hlsli', 'uint GetEyeIndexFromTexCoord'),
        excerpt(stage / 'native/Common/VR.hlsli', 'float2 ConvertFromStereoUV'),
        excerpt(stage / 'native/DeferredCompositeCS.hlsl', 'uint eyeIndex = Stereo::GetEyeIndexFromTexCoord'),
        excerpt(cs_source / 'src/Features/Upscaling.cpp', 'VRSubmitSourceRegion ResolveVRSubmitSourceRegion', 18),
        excerpt(cs_source / 'src/Features/Upscaling.cpp', '} else if (sourceUsesCombinedStereoLayout)', 7),
        excerpt(cs_source / 'src/Features/Upscaling.cpp', 'const bool presentationSourceHasFullSingleEye', 10),
        excerpt(cs_source / 'src/Features/Upscaling.cpp', 'auto dispatchFullEyes =', 7),
        excerpt(cs_source / 'src/State.cpp', 'data.BufferDim =', 4),
        excerpt(cs_source / 'src/Features/ScreenSpaceShadows.cpp', 'DispatchEye("Left Eye"', 9),
        excerpt(cs_source / 'src/XSEPlugin.cpp', 'if (ENB_API::RequestENBAPI())', 8),
    ]
    # Verify the packed helper assumptions also exist at the fetched public tip.
    # This does not imply that its C++ code matches the installed DLL.
    tip = subprocess.run(['git', '-C', str(cs_source), 'rev-parse', 'origin/cs-1.7-PL-VR'],
                         check=True, capture_output=True).stdout.decode('ascii').strip()
    tip_hlsl = subprocess.run(['git', '-C', str(cs_source), 'show', f'{tip}:package/Shaders/Common/VR.hlsli'],
                              check=True, capture_output=True).stdout
    tip_text = tip_hlsl.decode('utf-8')
    assert 'return (texCoord.x >= 0.5) ? 1 : 0;' in tip_text
    assert 'uv.x = 2 * uv.x - (float)a_eyeIndex;' in tip_text
    source_snapshot = artifact / 'source-snapshots'
    source_snapshot.mkdir(exist_ok=True)
    sources = [Path(__file__), INPUT / 'tests/AFWCSMonoCompatibilityTests.cpp',
               INPUT / 'tests/AFWCompactFeatureFixture.h', INPUT / 'CMakeLists.txt']
    receipts = []
    for index, path in enumerate(sources):
        target = source_snapshot / f'{index:02}-{path.name}'
        shutil.copyfile(path, target)
        receipts.append(dict(path=str(path.relative_to(ROOT)), sha256=sha(path), snapshot=str(target.relative_to(artifact))))
    for name in ('v134-cs-mono-build.log', 'v134-cs-mono-hardware.txt', 'v134-cs-mono-warp.txt'):
        shutil.copyfile(INPUT / 'build' / name, artifact / name)
    assert 'OCUAFWCSMonoCompatibilityTests.vcxproj ->' in (artifact / 'v134-cs-mono-build.log').read_text(encoding='utf-8-sig')
    report = dict(verified=True, generatedAt=datetime.now().astimezone().isoformat(),
                  nativeShaderSHA256=expected['nativeSHA256'], adaptedShaderSHA256=variants,
                  cameraJobSHA256=sha(camera / 'camera-job.json'), sourceManifestSHA256=sha(stage / 'shader-domain-manifest.json'),
                  capturedNativeSHA256=sha(Path(expected['nativeBytecodeFile'])),
                  compilerRecipeReproduced=True, globalVRDefineRemovalCompatibleABI=False,
                  devices=results, sources=receipts, sourceEvidence=source_evidence, inspectedPublicTip=tip,
                  executableSHA256=sha(INPUT / 'build/vs/Release/OCUAFWCSMonoCompatibilityTests.exe'),
                  installedBaseline=native_baseline['files'], installedCS=sha(GAME / 'Data/SKSE/Plugins/CommunityShaders.dll'),
                  installedShaderFilesUnchanged=len(native_sources), newDLLDeployed=False,
                  liveCompactAllocated=False, readinessMask=0, performanceMeasured=False, enbTested=False,
                  findings=['The captured installed deferred VR program interprets a compact image as two halves; all tested motion pixels are wrong.',
                            'The compact camera/UV adapter matches packed-reference color, normal and sky motion across both cameras and three grids.',
                            'Adapted group counts are approximately half the packed pass; GPU time or whole-pipeline savings were not measured.',
                            'Inspected public source accepts some single-eye color submissions but still assumes packed depth and two-eye internal workloads.',
                            'Removing VR globally changes the constant-buffer ABI and is not a compatible fix.',
                            'The inspected CS source disables its hooks/features when ENB is detected; ENB needs an independent adapter.'],
                  limitations=['Only one captured deferred shader executes here, using sky depth, zero reflectance and feature switches off.',
                               'Correct geometry, lighting effects, temporal history, UI, upscaling, ENB and XR remain unqualified.',
                               'Inspected public C++ source is not an exact reproduction of the installed DLL.'])
    assert installed_sources() == native_sources and baseline() == native_baseline
    (artifact / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(verified=True, matchedPixelsPerDevice=36948, devices=2,
                          newDLLDeployed=False, liveCompactAllocated=False, performanceMeasured=False)))


if __name__ == '__main__':
    main()
