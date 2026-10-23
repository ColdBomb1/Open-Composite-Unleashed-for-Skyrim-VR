"""V314: correct current water before history resolve; smooth its footprint edge."""
import json
import shutil
import subprocess
from pathlib import Path
from prepare_afw_direct_edges import ART, INPUT, SHADERS, sha, read, write

OUT=ART/'v314-direct-render-benchmark'

def main():
    OUT.mkdir(exist_ok=True)
    programs=OUT/'programs';programs.mkdir(exist_ok=True)
    manifest=read(ART/'v313-direct-render-benchmark/warp-programs.json')
    source=SHADERS/'water-detail.hlsl'
    compiler=INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    job=OUT/'compile-water.json';compiled=OUT/'compiled-water'
    write(job,dict(compileFile=str(source),entries=['main']))
    with (OUT/'compile-water.txt').open('w') as log:
        subprocess.run([str(compiler),'hardware',str(job),str(compiled)],check=True,stdout=log,stderr=subprocess.STDOUT)
    manifest['waterCurrentLayer']=read(compiled/'programs.json')[0]
    for key,value in manifest.items():
        for i,p in enumerate(value if isinstance(value,list) else [value]):
            original=Path(p['path']);assert sha(original)==p['sha256']
            destination=programs/f'{key}-{i}.dxbc';shutil.copyfile(original,destination);p['path']=str(destination)
    write(OUT/'warp-programs.json',manifest)
    synthetic=OUT/'world-test-programs';synthetic.mkdir(exist_ok=True)
    for p in (ART/'v313-direct-render-benchmark/world-test-programs').glob('*.cso'):
        shutil.copyfile(p,synthetic/p.name)
    write(OUT/'water-tests.json',dict(program=manifest['waterCurrentLayer'],currentLayer=True,worldPrograms=manifest))
    write(OUT/'program-preparation.json',dict(passed=True,compilerSHA256=sha(compiler),sources={str(source):sha(source)},
        changes=['water correction on current layer before history resolve','continuous water lookup footprint confidence'],
        unchanged=['V313 world/history/player/UI shaders','2% source guard','1% source fade','resolution'],
        newDispatches=0,newTextures=0,newCopies=0))
    print('V314 water shader prepared; all V313 programs retained.')

if __name__=='__main__':main()
