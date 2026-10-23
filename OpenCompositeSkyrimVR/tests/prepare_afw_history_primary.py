"""V318: motion-guided, preceding native eye as primary world appearance."""
import shutil, subprocess
from pathlib import Path
from prepare_afw_direct_edges import ART, INPUT, SHADERS, sha, read, write
OUT=ART/'v318-direct-render-benchmark'

def main():
    OUT.mkdir(exist_ok=True);programs=OUT/'programs';programs.mkdir(exist_ok=True)
    manifest=read(ART/'v317-direct-render-benchmark/warp-programs.json')
    compiler=INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe';source=SHADERS/'water-detail.hlsl'
    job=OUT/'compile-history-primary.json';compiled=OUT/'compiled-history-primary'
    write(job,dict(compileFile=str(source),entries=['main']))
    with (OUT/'compile-history-primary.txt').open('w') as log:
        subprocess.run([str(compiler),'hardware',str(job),str(compiled)],check=True,stdout=log,stderr=subprocess.STDOUT)
    manifest['waterHistoryPrimary']=read(compiled/'programs.json')[0]
    for key,entries,macros in [('historySecondaryWorld',['ScatterSeeds','GatherSeeds'],{'AFW_WORLD_PHASE':'0','AFW_CURRENT_SECONDARY':'1'}),
                               ('historyPrimaryWorld',['ScatterSeeds','GatherSeeds'],{'AFW_WORLD_PHASE':'1','AFW_HISTORY_PRIMARY':'1'}),
                               ('historyPrimaryResolve',['Resolve'],{'AFW_HISTORY_PRIMARY':'1','AFW_EDGE_OUTPUT':'1'})]:
        job=OUT/f'compile-{key}.json';folder=OUT/f'compiled-{key}'
        write(job,dict(compileSource=str(SHADERS),entries=entries,macros=macros))
        with (OUT/f'compile-{key}.txt').open('w') as log:
            subprocess.run([str(compiler),'hardware',str(job),str(folder)],check=True,stdout=log,stderr=subprocess.STDOUT)
        variants=read(folder/'programs.json');manifest[key]=variants if len(variants)>1 else variants[0]
    for key,value in manifest.items():
        for i,p in enumerate(value if isinstance(value,list) else [value]):
            src=Path(p['path']);assert sha(src)==p['sha256'];dst=programs/f'{key}-{i}.dxbc';shutil.copyfile(src,dst);p['path']=str(dst)
    write(OUT/'warp-programs.json',manifest)
    synthetic=OUT/'world-test-programs';synthetic.mkdir(exist_ok=True)
    for p in (ART/'v317-direct-render-benchmark/world-test-programs').glob('*.cso'):shutil.copyfile(p,synthetic/p.name)
    write(OUT/'water-tests.json',dict(program=manifest['waterHistoryPrimary'],currentLayer=True,temporal=True,appearance=True,historyPrimary=True,worldPrograms=manifest))
    write(OUT/'program-preparation.json',dict(passed=True,compilerSHA256=sha(compiler),sources={str(SHADERS/n):sha(SHADERS/n) for n in ('water-detail.hlsl','mesh.hlsl','gather.hlsl')},
        newDispatches=0,newFrameCopies=0,newTextures=0,
        policy='preceding native target-eye appearance via current backwards motion and actual cameras; current other eye fallback; existing hole fill last',
        unchanged=['water temporal path','player/UI/edge fill programs','native rendering reductions','resolution'],
        executionOrder='history scatter/gather, selective current scatter/gather, moving/water fallback, resolve, existing player/UI',
        addedWork='same dispatch count; history runs first and secondary color sampling skips validated history; live GPU cost must be measured'))

if __name__=='__main__':main()
