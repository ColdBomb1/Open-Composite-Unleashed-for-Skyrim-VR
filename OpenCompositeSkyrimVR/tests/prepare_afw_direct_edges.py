"""V313: carry existing source-edge confidence through background composition."""
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT/'OpenCompositeSkyrimVR/tests/artifacts'
OUT = ART/'v313-direct-render-benchmark'
INPUT = ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
SHADERS = ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye'

def read(p): return json.loads(p.read_text())
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def write(p, v): p.write_text(json.dumps(v, indent=2)+'\n')

def main():
    OUT.mkdir(exist_ok=True)
    programs=OUT/'programs';programs.mkdir(exist_ok=True)
    compiler=INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    manifest=read(ART/'v312-direct-render-benchmark/warp-programs.json')
    sources={}
    def expand(name):
        path=SHADERS/name;sources[str(path)]=sha(path)
        return re.sub(r'#include "([^"]+)"',lambda m:expand(m[1]),path.read_text())
    for key,name,macros in (
        ('edgeResolve','mesh.hlsl',dict(AFW_EDGE_OUTPUT='1')),
        ('edgeCompose','player-geometry-composite.hlsl',dict(AFW_COMPOSE_UI='1',AFW_WORLD_BACKGROUND='1',AFW_REPAIR_GAPS='1',AFW_EDGE_CONFIDENCE='1')),
        ('edgeBackground','world-background.hlsl',dict(AFW_EDGE_CONFIDENCE='1'))):
        expanded=OUT/f'{key}-expanded.hlsl';expanded.write_text(expand(name))
        job=OUT/f'compile-{key}.json';folder=OUT/f'compiled-{key}'
        write(job,dict(compileFile=str(expanded),entries=['Resolve' if key=='edgeResolve' else 'Main'],macros=macros))
        with (OUT/f'compile-{key}.txt').open('w') as log:
            subprocess.run([str(compiler),'hardware',str(job),str(folder)],check=True,stdout=log,stderr=subprocess.STDOUT)
        manifest[key]=read(folder/'programs.json')[0]
    for key,value in manifest.items():
        for i,p in enumerate(value if isinstance(value,list) else [value]):
            original=Path(p['path']);assert sha(original)==p['sha256']
            dest=programs/f'{key}-{i}.dxbc';shutil.copyfile(original,dest);p['path']=str(dest)
    write(OUT/'warp-programs.json',manifest)
    synthetic=OUT/'world-test-programs';synthetic.mkdir(exist_ok=True)
    for p in (ART/'v312-direct-render-benchmark/world-test-programs').glob('*.cso'):
        shutil.copyfile(p,synthetic/p.name)
    write(OUT/'program-preparation.json',dict(passed=True,compilerSHA256=sha(compiler),sources=sources,
        changes=['confidence-aware background donors','continuous observed-to-estimated edge transition'],
        unchanged=['all V312 world/history/water/player raster/UI programs','crop','resolution'],
        newFullResolutionTextures=1,textureBytesPerPixel=1,newDispatches=0))
    print('V313 edge consumers compiled; all V312 programs preserved.')

if __name__=='__main__': main()
