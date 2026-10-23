"""Build specialized world kernels; compare with frozen V310 bytecode offline."""
import hashlib
import argparse
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT/'OpenCompositeSkyrimVR/tests/artifacts'
OUT = ART/'v311-direct-render-benchmark'
INPUT = ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
SHADERS = ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye'

def read(p): return json.loads(p.read_text())
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def write(p, v): p.write_text(json.dumps(v, indent=2)+'\n')

def prepare():
    OUT.mkdir(exist_ok=True)
    programs = OUT/'programs'; programs.mkdir(exist_ok=True)
    compiler = INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    compiled = []
    for phase in range(2):
        macros = {'AFW_WORLD_PHASE': str(phase)}
        job = OUT/f'compile-phase{phase}.json'
        write(job, dict(compileSource=str(SHADERS), entries=['ScatterSeeds','GatherSeeds'], macros=macros))
        folder = OUT/f'compiled-phase{phase}'
        with (OUT/f'compile-phase{phase}.txt').open('w') as log:
            subprocess.run([str(compiler),'hardware',str(job),str(folder)],check=True,stdout=log,stderr=subprocess.STDOUT)
        compiled.append(read(folder/'programs.json'))
    source_version = 310 if OUT.name.startswith('v311-') else 311
    manifest = read(ART/f'v{source_version}-direct-render-benchmark/warp-programs.json')
    manifest['referenceWorld'] = [dict(p) for p in manifest['world']]
    if 'historyWorld' in manifest:
        manifest['referenceHistoryWorld'] = [dict(p) for p in manifest['historyWorld']]
    manifest['world'][:2] = compiled[0]
    manifest['historyWorld'] = compiled[1]
    if source_version>=311:
        job=OUT/'compile-packed-ui.json';folder=OUT/'compiled-packed-ui'
        write(job,dict(compileFile=str(SHADERS/'ui-compose.hlsl'),entries=['MainPacked']))
        with (OUT/'compile-packed-ui.txt').open('w') as log:
            subprocess.run([str(compiler),'hardware',str(job),str(folder)],check=True,stdout=log,stderr=subprocess.STDOUT)
        manifest['uiComposePacked']=read(folder/'programs.json')[0]
    for key, value in manifest.items():
        for i, p in enumerate(value if isinstance(value,list) else [value]):
            original = Path(p['path']); assert sha(original)==p['sha256']
            dest = programs/f'{key}-{i}.dxbc'; shutil.copyfile(original,dest); p['path']=str(dest)
    write(OUT/'warp-programs.json',manifest)
    write(OUT/'program-preparation.json',dict(passed=True,compilerSHA256=sha(compiler),
        sources={str(SHADERS/n):sha(SHADERS/n) for n in ('mesh.hlsl','gather.hlsl','water-detail.hlsl','ui-compose.hlsl')},
        unchanged=['Resolve','BuildSourceCameraMotion','player','water'],
        changes=['phase-specialized current/history kernels', 'skip already-failed center seed'] +
                (['direct packed UI destination'] if source_version>=311 else []),fusionRejected=True))
    synthetic=OUT/'world-test-programs';synthetic.mkdir(exist_ok=True)
    for entry,name in zip(manifest['world']+manifest['historyWorld'],
                          ('scatter','gather','resolve','camera','history-scatter','history-gather')):
        shutil.copyfile(entry['path'],synthetic/(name+'.cso'))
    cost = read(ART/'v299-producer/component-cost/world-job.json')
    cost.update(programs=manifest['world'],historyPrograms=manifest['historyWorld'],referencePrograms=manifest['referenceWorld'],
                iterations=8,samples=9,debug=False)
    if 'referenceHistoryWorld' in manifest:
        cost['referenceHistoryPrograms'] = manifest['referenceHistoryWorld']
    write(OUT/'world-cost-job.json',cost)
    print(f'{OUT.name}: variants compiled; saved full-resolution comparison prepared.')

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--version',type=int,default=311);args=parser.parse_args()
    assert args.version>=311
    OUT=ART/f'v{args.version}-direct-render-benchmark'
    prepare()
