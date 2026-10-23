"""Prepare or reuse verified live quality shaders; no historical replay."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT/'OpenCompositeSkyrimVR/tests/artifacts'
OUT = ART/'v309-direct-render-benchmark'
INPUT = ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
SHADERS = ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye'


def read(p): return json.loads(p.read_text())
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def write(p, v): p.write_text(json.dumps(v, indent=2)+'\n')


def prepare():
    OUT.mkdir(exist_ok=True)
    programs = OUT/'programs'
    programs.mkdir(exist_ok=True)
    compiler = INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    job = OUT/'compile.json'
    write(job, dict(compileSource=str(SHADERS)))
    with (OUT/'compile.txt').open('w') as log:
        subprocess.run([str(compiler), 'hardware', str(job), str(OUT/'compiled-world')],
                       check=True, stdout=log, stderr=subprocess.STDOUT)
    manifest = read(ART/'v308-direct-render-benchmark/warp-programs.json')
    compiled = read(OUT/'compiled-world/programs.json')
    assert [p['entry'] for p in compiled] == ['ScatterSeeds', 'GatherSeeds', 'Resolve', 'BuildSourceCameraMotion']
    for i in (0, 1, 3):
        assert compiled[i]['sha256'] == manifest['world'][i]['sha256'], 'Unexpected change outside Resolve'
    assert compiled[2]['sha256'] != manifest['world'][2]['sha256']
    manifest['world'] = compiled
    prior = read(ART/'v288-water-color-disparity/scene-job.json')
    manifest['waterDetail'] = prior['finishedWaterDetailProgram']
    water_hashes = {'c742f2f303a5cf8aa7c5a1f56dd565958a1d5533018f5165b5e51dd4083a4d73',
                    '040d2824e9509026f0b897614ebdb39da8d4aa32886409c619da7a24c9a54681'}
    manifest['waterMaterials'] = [p['original'] for p in prior['programs'] if p['original']['sha256'] in water_hashes]
    assert len(manifest['waterMaterials']) == 2
    for key, value in manifest.items():
        for i, p in enumerate(value if isinstance(value, list) else [value]):
            source = Path(p['path'])
            assert sha(source) == p['sha256']
            dest = programs/f'{key}-{i}.dxbc'
            shutil.copyfile(source, dest)
            p['path'] = str(dest)
    write(OUT/'warp-programs.json', manifest)
    write(OUT/'program-preparation.json', dict(passed=True, compilerSHA256=sha(compiler),
        sources={str(SHADERS/n):sha(SHADERS/n) for n in ('mesh.hlsl', 'gather.hlsl', 'water-detail.hlsl')},
        changedWorldEntries=['Resolve'], reusedWaterModel=1))
    print('V309 world resolve compiled; other world shaders identical; qualified water programs copied.')


def reuse(version, source_version):
    assert version > source_version >= 309
    source = ART/f'v{source_version}-direct-render-benchmark'
    output = ART/f'v{version}-direct-render-benchmark'
    previous = read(source/'program-preparation.json')
    assert previous['passed']
    assert all(sha(Path(p)) == h for p, h in previous['sources'].items()), 'Shader source changed; compile instead'
    output.mkdir(exist_ok=True)
    programs = output/'programs'
    programs.mkdir(exist_ok=True)
    manifest = read(source/'warp-programs.json')
    for key, value in manifest.items():
        for i, p in enumerate(value if isinstance(value, list) else [value]):
            original = Path(p['path'])
            assert sha(original) == p['sha256']
            dest = programs/f'{key}-{i}.dxbc'
            shutil.copyfile(original, dest)
            p['path'] = str(dest)
    write(output/'warp-programs.json', manifest)
    write(output/'program-preparation.json', dict(passed=True, sources=previous['sources'],
        reusedManifest=str(source/'warp-programs.json'), reusedManifestSHA256=sha(source/'warp-programs.json'),
        changedWorldEntries=[], reusedWaterModel=1, shadersRecompiled=False))
    print(f'V{version}: reused verified V{source_version} programs; shader sources and bytecode unchanged.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--version', type=int, default=309)
    parser.add_argument('--reuse', type=int)
    args = parser.parse_args()
    if args.reuse is not None:
        reuse(args.version, args.reuse)
    else:
        assert args.version == 309, 'Use --reuse for a later build with unchanged shader sources'
        prepare()
