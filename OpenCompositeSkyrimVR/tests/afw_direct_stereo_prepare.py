"""Prepare native-coordinate camera selectors without staging compact images.

This reuses frozen, byte-for-byte reproduced native recipes. Only the vertex
camera selector changes. The complete original UV/placement/constant-buffer
math remains intact. No game files are changed and no test is armed.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'OpenCompositeSkyrimVR/tests'
ARTIFACTS = TESTS / 'artifacts'
INPUT = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + '\n')


def selector_overlay(source):
    # All other functions, including stereo UVs and native clip/cull placement,
    # stay byte-for-byte unchanged. This deliberately does NOT use compact VR.hlsli.
    pattern = r'(\buint\s+GetEyeIndexVS\(uint instanceID = 0\)\s*\{)([^{}]*)(\})'
    matches = list(re.finditer(pattern, source))
    if len(matches) != 1 or 'return StereoEnabled * (instanceID & 1);' not in matches[0][2]:
        raise ValueError('Unreviewed vertex camera selector')
    return re.sub(pattern, lambda m: m[1] + '\n        return AFW_COMPACT_EYE;\n\t' + m[3], source)


def compute_overlay(source, output_name):
    # These two kernels use DispatchThreadID only, with no cooperative group
    # operations. Keep all native arithmetic; translate the launch coordinate.
    signatures = re.findall(r'\[numthreads\(8, 8, 1\)\]\s*void main\(uint3 (\w+) : SV_DispatchThreadID\)', source)
    if not signatures or re.search(r'groupshared|GroupMemoryBarrier|SV_GroupID|SV_GroupThreadID|SV_GroupIndex', source):
        raise ValueError('Compute kernel requires a different launch contract')
    return '#define main AFWDirectOriginalMain\n' + source + f'''
#undef main
[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID)
{{
    uint width, height;
    {output_name}.GetDimensions(width, height);
    uint eyeWidth = width / 2;
    if (id.x >= eyeWidth || id.y >= height) return;
    id.x += AFW_COMPACT_EYE * eyeWidth;
    AFWDirectOriginalMain(id);
}}
'''


def prepare(output):
    start = time.monotonic()
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    source = Path(read(ARTIFACTS/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])
    catalog = read(ARTIFACTS/'v170-native-coordinates/camera-job.json')
    # Windows can service its compiler DLL. Record the current compiler but
    # still require byte-for-byte native reproduction for EVERY recipe.
    recorded_compiler = catalog['compilerSHA256']
    compiler = Path(os.environ['SystemRoot'])/'System32/D3DCompiler_47.dll'
    catalog['compilerSHA256'] = sha(compiler)
    # Limit to source-reviewed families whose InstanceID only selects the eye.
    # Reject any new use rather than treating an even instance count as proof.
    reviewed = {'Lighting.hlsl', 'Utility.hlsl', 'Effect.hlsl', 'Water.hlsl',
                'Sky.hlsl', 'RunGrass.hlsl', 'DistantTree.hlsl'}
    for request in catalog['requests']:
        recipe = request['recipe']
        if recipe['path'] not in reviewed or recipe['profile'] != 'vs_5_0':
            raise ValueError('Unreviewed geometry recipe')
        code = (source/recipe['path']).read_text()
        remaining = re.sub(r'//[^\n]*|/\*.*?\*/', '', code, flags=re.S)
        remaining = re.sub(r'\buint\s+InstanceID\s*:\s*SV_INSTANCEID\s*;', '', remaining, flags=re.I)
        remaining = re.sub(r'Stereo::GetEyeIndexVS\(\s*#\s*(?:ifdef VR|if defined\(VR\))\s*input.InstanceID\s*#\s*endif\s*\)', '', remaining)
        if re.search(r'\bInstanceID\b', remaining):
            raise ValueError(f'InstanceID has an additional use: {recipe["path"]}')
    compute_catalog = read(ARTIFACTS/'v168-connected-compute/camera-job.json')
    if compute_catalog['sources'] != catalog['sources']:
        raise ValueError('Compute and geometry source domains differ')
    compute_outputs = {'DeferredCompositeCS.hlsl': 'MainRW', 'SubsurfaceScattering/SeparableSSSCS.hlsl': 'SSSRW'}
    computes = [r for r in compute_catalog['requests'] if r['recipe']['path'] in compute_outputs and
                r['recipe']['profile'] == 'cs_5_0']
    if len(computes) != 2:
        raise ValueError('Expected exact deferred/Burley recipe pair')
    existing = {r['ordinal'] for r in catalog['requests']}
    if existing.intersection(r['ordinal'] for r in computes):
        raise ValueError('Recipe ordinal collision')
    catalog['requests'] += computes
    overlay = output/'overlay'
    (overlay/'Common').mkdir(parents=True)
    original = source/'Common/VR.hlsli'
    if sha(original) != catalog['sources']['Common/VR.hlsli']:
        raise ValueError('Native source changed')
    # newline='' preserves the untouched source text exactly.
    with original.open(newline='') as f:
        text = f.read()
    with (overlay/'Common/VR.hlsli').open('w', newline='') as f:
        f.write(selector_overlay(text))
    for name, output_name in compute_outputs.items():
        original_compute = source/name
        if sha(original_compute) != catalog['sources'][name]:
            raise ValueError('Native compute source changed')
        target = overlay/name
        target.parent.mkdir(parents=True, exist_ok=True)
        with original_compute.open(newline='') as f:
            text = f.read()
        with target.open('w', newline='') as f:
            f.write(compute_overlay(text, output_name))
    # Existing offline compiler requires this marker. It is not included by any
    # native source and defines no compact-domain behavior.
    (overlay/'Common/AFWCompactDomain.hlsli').write_text('// Native-coordinate selector; no compact domain.\n')
    manifest = {'overlayFiles': [dict(path=p.relative_to(overlay).as_posix(), sha256=sha(p))
                                 for p in sorted(overlay.rglob('*')) if p.is_file()]}
    catalog['bytecodeOutput'] = str(output/'bytecode')
    write(output/'camera-job.json', catalog)
    write(output/'overlay-manifest.json', manifest)
    binary = INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'
    with (output/'compile.txt').open('w') as log:
        subprocess.run([str(binary), str(source), str(overlay), str(output/'camera-job.json'),
                        str(output/'overlay-manifest.json'), str(output/'camera-results.jsonl')],
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    rows = [json.loads(s) for s in (output/'camera-results.jsonl').read_text().splitlines()]
    requests = {r['ordinal']: r for r in catalog['requests']}
    if len(rows) != len(requests) or {r['ordinal'] for r in rows} != set(requests):
        raise ValueError('Missing/duplicated compiler results')
    programs = []
    for row in rows:
        request = requests[row['ordinal']]
        if (not row.get('native', {}).get('matched') or row['native']['reproducedSHA256'] != request['nativeSHA256']
                or row.get('error') or row.get('recipe') != request['recipe']):
            raise ValueError(f'Native source reproduction failed: {request["nativeSHA256"]}')
        variants = row['variants']
        if len(variants) != 2 or [v['eye'] for v in variants] != [0, 1]:
            raise ValueError('Physical camera pair missing')
        for variant in variants:
            if not variant['compiled'] or not variant['compatibleABI'] or sha(Path(variant['bytecodeFile'])) != variant['sha256']:
                raise ValueError('Camera selector compile/ABI failed')
        programs.append(dict(original=dict(path=request['nativeBytecodeFile'], sha256=request['nativeSHA256']),
            cameras=[dict(path=v['bytecodeFile'], sha256=v['sha256']) for v in variants],
            stage=2 if request['recipe']['profile']=='cs_5_0' else 0,
            family=request['recipe']['path'], recipe=request['recipe']))
    result = dict(schema=1, kind='native_coordinate_direct_selectors', programs=programs,
        passed=True, nativeRecipesReproduced=len(rows), constantBuffersUnchanged=True,
        pixelShadersUnchanged=True, textureStorageUnchanged=True, installedFilesChanged=False,
        nativeWorkSuppressedInGame=False, performanceMeasured=False, deploymentReady=False,
        seconds=time.monotonic()-start, compilerBinarySHA256=sha(binary),
        compiler=dict(path=str(compiler), sha256=sha(compiler), historicalSHA256=recorded_compiler),
        generatorSHA256=sha(Path(__file__)), overlay=manifest)
    write(output/'direct-programs.json', result)
    print(json.dumps({k: result[k] for k in ('passed', 'nativeRecipesReproduced', 'seconds', 'deploymentReady')}, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    prepare(parser.parse_args().output)
