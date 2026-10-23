"""Prepare offline-only source appearance-motion experiment; no deployment."""
import subprocess
import argparse
import shutil
from pathlib import Path
from prepare_afw_direct_edges import ART, INPUT, SHADERS, read, write, sha

OUT = ART / 'v320-direct-render-benchmark'


def compile_shader(name, args):
    write(OUT / (name + '.json'), args)
    with (OUT / (name + '.txt')).open('w') as log:
        subprocess.run([str(INPUT / 'build/vs/Release/OCUAFWFinishedWarpTests.exe'), 'hardware',
                        str(OUT / (name + '.json')), str(OUT / name)], check=True, stdout=log, stderr=subprocess.STDOUT)
    return read(OUT / name / 'programs.json')[0]


def main(detail=False,variant='',spacing=3,correlation=False):
    global OUT
    if variant: OUT=OUT/variant
    elif detail: OUT=OUT/'detail'
    OUT.mkdir(parents=True,exist_ok=True)
    manifest = read(ART / 'v318-direct-render-benchmark/warp-programs.json')
    material_macros={'AFW_MATERIAL_TAP_SPACING':str(spacing)}
    if correlation: material_macros['AFW_MATERIAL_CORRELATION']='1'
    manifest['materialMotion'] = compile_shader('material', dict(compileFile=str(SHADERS / 'material-motion.hlsl'), entries=['main'],macros=material_macros))
    macros={'AFW_WORLD_PHASE': '1', 'AFW_HISTORY_PRIMARY': '1', 'AFW_MATERIAL_MOTION': '1'}
    if detail: macros.update(AFW_HISTORY_CUBIC='0.5',AFW_HISTORY_DETAIL_GATE='1')
    manifest['historyPrimaryWorld'][1] = compile_shader('gather', dict(compileSource=str(SHADERS), entries=['GatherSeeds'],macros=macros))
    write(OUT / 'warp-programs.json', manifest)
    write(OUT / 'preparation.json', dict(runtimeReady=False, offlineOnly=True, sourceOnly=True,
        detail=detail,spacing=spacing,correlation=correlation,sources={str(SHADERS/n):sha(SHADERS/n) for n in ('mesh.hlsl','gather.hlsl','material-motion.hlsl')},
        policy='history color follows bounded residual water appearance motion; camera/depth/coverage/player/UI unchanged'))


def select_detail(variant='detail'):
    """Package an already reviewed candidate; this never deploys game files."""
    root=OUT;candidate=root/variant
    preparation=read(candidate/'preparation.json')
    assert preparation['detail'] and all(sha(Path(p))==h for p,h in preparation['sources'].items())
    manifest=read(candidate/'warp-programs.json');programs=root/'programs';programs.mkdir(exist_ok=True)
    for key,value in manifest.items():
        for i,p in enumerate(value if isinstance(value,list) else [value]):
            source=Path(p['path']);assert sha(source)==p['sha256'];target=programs/f'{key}-{i}.dxbc'
            shutil.copyfile(source,target);p['path']=str(target)
    write(root/'warp-programs.json',manifest)
    baseline=read(ART/'v318-direct-render-benchmark/warp-programs.json')
    write(root/'water-tests.json',dict(program=manifest['waterHistoryPrimary'],materialMotion=manifest['materialMotion'],
        currentLayer=True,temporal=True,appearance=True,historyPrimary=True,worldPrograms=manifest,
        waterStability=preparation.get('correlation',False),historyFilterControl=baseline['historyPrimaryWorld'][1]))
    dest=root/'world-test-programs';dest.mkdir(exist_ok=True)
    for p in (ART/'v318-direct-render-benchmark/world-test-programs').glob('*.cso'):shutil.copyfile(p,dest/p.name)
    preparation.update(selectedVariant=variant,runtimeIntegrated=True,runtimeReady=False,gamePerformanceMeasured=False)
    write(root/'preparation.json',preparation)
    print(f'{root.name} selected programs packaged; game files unchanged')


if __name__ == '__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--detail',action='store_true');parser.add_argument('--select-detail',action='store_true')
    parser.add_argument('--version',type=int,default=320)
    parser.add_argument('--variant',default='');parser.add_argument('--spacing',type=int,choices=[1,2,3],default=3)
    parser.add_argument('--correlation',action='store_true')
    args=parser.parse_args()
    OUT=ART/f'v{args.version}-direct-render-benchmark'
    if args.variant and Path(args.variant).name!=args.variant:raise ValueError('variant must be a single directory name')
    if args.select_detail:select_detail(args.variant or 'detail')
    else:
        main(args.detail,args.variant,args.spacing,args.correlation)
