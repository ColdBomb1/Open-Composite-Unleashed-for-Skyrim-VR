"""Package unchanged shaders for bounded native/reference comparison evidence."""
import argparse
import shutil
from pathlib import Path
from prepare_afw_direct_edges import ART, sha, read, write

OUT = ART/'v316-direct-render-benchmark'


def main(version=316, source_version=315):
    global OUT
    OUT = ART/f'v{version}-direct-render-benchmark'
    source = ART/f'v{source_version}-direct-render-benchmark'
    programs = OUT/'programs';programs.mkdir(parents=True, exist_ok=True)
    copied = {}
    def assets(value):
        if isinstance(value, dict):
            if 'path' in value and 'sha256' in value:
                p=Path(value['path']);assert sha(p)==value['sha256']
                if str(p) not in copied:
                    target=programs/f'{len(copied):03d}-{p.name}'
                    shutil.copyfile(p,target);copied[str(p)]=str(target)
                return dict(value,path=copied[str(p)])
            return {k:assets(v) for k,v in value.items()}
        if isinstance(value,list):return [assets(v) for v in value]
        return value
    manifest = assets(read(source/'warp-programs.json'))
    write(OUT/'warp-programs.json', manifest)
    (OUT/'world-test-programs').mkdir(exist_ok=True)
    for p in (source/'world-test-programs').glob('*.cso'):
        shutil.copyfile(p, OUT/'world-test-programs'/p.name)
    if (source/'water-tests.json').exists():
        write(OUT/'water-tests.json',assets(read(source/'water-tests.json')))
    else:
        write(OUT/'water-tests.json', dict(program=manifest['waterTemporal'], currentLayer=True, temporal=True, worldPrograms=manifest))
    if 'nativeWaterHistory' in manifest:
        shutil.copyfile(source/'native-water-history.hlsl',OUT/'native-water-history.hlsl')
        write(OUT/'native-water-programs.json',assets(read(source/'native-water-programs.json')))
    write(OUT/'program-preparation.json', dict(passed=True, allShadersUnchanged=True, sourceVersion=source_version,
        policy='paired source/reference diagnostic; no proposed image-quality changes', captureBudgetBytes=4*1024**3))
    print(f'V{version} paired diagnostic programs prepared; all V{source_version} shaders unchanged.')


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version',type=int,default=316)
    parser.add_argument('--source-version',type=int,default=315)
    args=parser.parse_args();main(args.version,args.source_version)
