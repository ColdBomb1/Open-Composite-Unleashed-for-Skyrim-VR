"""V317: guarded static opaque appearance in the existing water/current pass."""
import subprocess, shutil
from pathlib import Path
from prepare_afw_direct_edges import ART, INPUT, SHADERS, sha, read, write
OUT=ART/'v317-direct-render-benchmark'


def main():
    OUT.mkdir(exist_ok=True);programs=OUT/'programs';programs.mkdir(exist_ok=True)
    manifest=read(ART/'v316-direct-render-benchmark/warp-programs.json')
    compiler=INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe';source=SHADERS/'water-detail.hlsl'
    job=OUT/'compile-appearance.json';compiled=OUT/'compiled-appearance'
    write(job,dict(compileFile=str(source),entries=['main']))
    with (OUT/'compile-appearance.txt').open('w') as log:
        subprocess.run([str(compiler),'hardware',str(job),str(compiled)],check=True,stdout=log,stderr=subprocess.STDOUT)
    manifest['waterAppearance']=read(compiled/'programs.json')[0]
    for key,value in manifest.items():
        for i,p in enumerate(value if isinstance(value,list) else [value]):
            src=Path(p['path']);assert sha(src)==p['sha256'];dst=programs/f'{key}-{i}.dxbc';shutil.copyfile(src,dst);p['path']=str(dst)
    write(OUT/'warp-programs.json',manifest)
    synthetic=OUT/'world-test-programs';synthetic.mkdir(exist_ok=True)
    for p in (ART/'v316-direct-render-benchmark/world-test-programs').glob('*.cso'):shutil.copyfile(p,synthetic/p.name)
    write(OUT/'water-tests.json',dict(program=manifest['waterAppearance'],currentLayer=True,temporal=True,appearance=True,worldPrograms=manifest))
    write(OUT/'program-preparation.json',dict(passed=True,compilerSHA256=sha(compiler),sources={str(source):sha(source)},
        newDispatches=0,newFrameCopies=0,newTextures=0,
        policy='same-eye native appearance only on opaque surfaces with current and old depth/motion/player checks; current fallback',
        unchanged=['world/player/UI/edge programs','source crop','resolution','native rendering reductions','water temporal equations']))
    print('V317 static appearance shader prepared.')


if __name__=='__main__':main()
