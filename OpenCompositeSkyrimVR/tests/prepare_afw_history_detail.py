"""V319: guarded Catmull-Rom history color, with an UNORM8 detail floor."""
import shutil
import subprocess
from pathlib import Path
from prepare_afw_direct_edges import ART, INPUT, SHADERS, sha, read, write

OUT=ART/'v319-direct-render-benchmark'


def main():
    OUT.mkdir(exist_ok=True);programs=OUT/'programs';programs.mkdir(exist_ok=True)
    baseline=read(ART/'v318-direct-render-benchmark/warp-programs.json')
    manifest=read(ART/'v318-direct-render-benchmark/warp-programs.json')
    compiler=INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    write(OUT/'compile-detail.json',dict(compileSource=str(SHADERS),entries=['GatherSeeds'],macros={
        'AFW_WORLD_PHASE':'1','AFW_HISTORY_PRIMARY':'1','AFW_HISTORY_CUBIC':'0.5','AFW_HISTORY_DETAIL_GATE':'1'}))
    with (OUT/'compile-detail.txt').open('w') as log:
        subprocess.run([str(compiler),'hardware',str(OUT/'compile-detail.json'),str(OUT/'compiled-detail')],check=True,stdout=log,stderr=subprocess.STDOUT)
    manifest['historyPrimaryWorld'][1]=read(OUT/'compiled-detail/programs.json')[0]
    for key,value in manifest.items():
        for i,p in enumerate(value if isinstance(value,list) else [value]):
            src=Path(p['path']);assert sha(src)==p['sha256'];dst=programs/f'{key}-{i}.dxbc';shutil.copyfile(src,dst);p['path']=str(dst)
    write(OUT/'warp-programs.json',manifest)
    write(OUT/'water-tests.json',dict(program=manifest['waterHistoryPrimary'],currentLayer=True,temporal=True,appearance=True,historyPrimary=True,
        worldPrograms=manifest,historyFilterControl=baseline['historyPrimaryWorld'][1]))
    synthetic=OUT/'world-test-programs';synthetic.mkdir(exist_ok=True)
    for p in (ART/'v318-direct-render-benchmark/world-test-programs').glob('*.cso'):shutil.copyfile(p,synthetic/p.name)
    report=dict(passed=True,compilerSHA256=sha(compiler),sources={str(SHADERS/n):sha(SHADERS/n) for n in ('mesh.hlsl','gather.hlsl')},
        policy='history color only; Catmull-Rom after geometry and current visibility; bounded to original four-tap color range; depth/player/border checks on wider footprint; continuous detail gate',
        unchanged=['depth','coverage','current eye sampling','moving-surface fallback','water fallback','player and UI','native render reductions','resolution'],
        addedDispatches=0,addedTextures=0,addedFrameCopies=0,gamePerformanceMeasured=False,changedStage='history gather color only')
    write(OUT/'preparation.json',report)
    print('V319 programs prepared; only history gather shader differs from V318')


if __name__=='__main__':main()
