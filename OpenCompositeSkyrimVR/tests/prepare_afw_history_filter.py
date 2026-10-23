"""Compile bounded V319 history-color experiments; never modifies V318 evidence."""
import argparse
import shutil
import subprocess
from prepare_afw_direct_edges import ART, INPUT, SHADERS, sha, read, write


def main(name, strength, blocks=False, detail_gate=False, cross=False):
    root = ART / 'v319-direct-render-benchmark'
    # Frozen experimental source retains rejected variants; production source
    # contains only the selected, bounded cubic implementation.
    source=root/'filter-experiment-source'
    out = root / name
    out.mkdir(parents=True, exist_ok=True)
    manifest = read(ART / 'v318-direct-render-benchmark/warp-programs.json')
    compiler = INPUT / 'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    job = out / 'compile.json'
    macros={'AFW_WORLD_PHASE': '1', 'AFW_HISTORY_PRIMARY': '1'}
    macros.update({'AFW_HISTORY_CUBIC':str(strength)} if strength>0 else {'AFW_HISTORY_TIGHT':'1'})
    if blocks:macros['AFW_HISTORY_BLOCKS']='1'
    if detail_gate:macros['AFW_HISTORY_DETAIL_GATE']='1'
    if cross:
        assert not blocks
        macros['AFW_HISTORY_CROSS']='1'
    write(job, dict(compileSource=str(source), entries=['GatherSeeds'], macros=macros))
    with (out / 'compile.txt').open('w') as log:
        subprocess.run([str(compiler), 'hardware', str(job), str(out / 'compiled')], check=True, stdout=log, stderr=subprocess.STDOUT)
    manifest['historyPrimaryWorld'][1] = read(out / 'compiled/programs.json')[0]
    write(out / 'warp-programs.json', manifest)
    write(out / 'preparation.json', dict(sources={str(source / n): sha(source / n) for n in ('mesh.hlsl', 'gather.hlsl')},
        cubicStrength=strength, blocks=blocks, detailGate=detail_gate,cross=cross, addedTextures=0, addedDispatches=0, changedStage='history gather color only'))
    for n in ('mesh.hlsl','gather.hlsl'):shutil.copyfile(source/n,out/n)
    write(out/'water-tests.json',dict(program=manifest['waterHistoryPrimary'],currentLayer=True,temporal=True,appearance=True,historyPrimary=True,
        worldPrograms=manifest,historyFilterControl=read(ART/'v318-direct-render-benchmark/warp-programs.json')['historyPrimaryWorld'][1]))
    print(out)


if __name__ == '__main__':
    p = argparse.ArgumentParser(); p.add_argument('--name', default='cubic-half'); p.add_argument('--strength', type=float, default=.5)
    p.add_argument('--blocks',action='store_true');p.add_argument('--detail-gate',action='store_true')
    p.add_argument('--cross',action='store_true');args = p.parse_args(); main(args.name, args.strength,args.blocks,args.detail_gate,args.cross)
