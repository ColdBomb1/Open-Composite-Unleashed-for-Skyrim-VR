"""V323: retain V322 rendering; capture consecutive upstream water crops."""
import json
import argparse
import shutil
from pathlib import Path
from afw_direct_stereo_benchmark import ARTIFACTS, sha, read, write


def main(version=323,source_version=322,offcenter=False):
    source = ARTIFACTS/f'v{source_version}-direct-render-benchmark'
    out = ARTIFACTS/f'v{version}-direct-render-benchmark'
    programs = out/'programs'
    programs.mkdir(parents=True, exist_ok=True)
    copied = {}

    def assets(value):
        if isinstance(value, dict):
            if 'path' in value and 'sha256' in value:
                original = Path(value['path'])
                assert sha(original) == value['sha256']
                if str(original) not in copied:
                    target = programs/f'{len(copied):03d}-{original.name}'
                    shutil.copyfile(original, target)
                    copied[str(original)] = str(target)
                return dict(value, path=copied[str(original)])
            return {k: assets(v) for k, v in value.items()}
        if isinstance(value, list):
            return [assets(v) for v in value]
        return value

    for name in ('warp-programs.json', 'water-tests.json'):
        write(out/name, assets(read(source/name)))
    (out/'world-test-programs').mkdir(exist_ok=True)
    for p in (source/'world-test-programs').glob('*.cso'):
        shutil.copyfile(p, out/'world-test-programs'/p.name)
    if (source/'native-water-programs.json').exists():
        write(out/'native-water-programs.json',assets(read(source/'native-water-programs.json')))
        shutil.copyfile(source/'native-water-history.hlsl',out/'native-water-history.hlsl')
    write(out/'source-preparation.json', dict(passed=True, sourceVersion=source_version,
        renderingShadersUnchanged=True, inputFiles=[dict(path=p, sha256=sha(p)) for p in copied],
        captureWindows=[0,1,2,5] if offcenter else [0, 1, 5], framesPerWindow=8, cropPixels=[896,384] if offcenter else [384, 256],
        cropCentersByEye=[[[.45,.41]],[[.235,.41]]] if offcenter else None,
        cropCenters=None if offcenter else [[.5, .35], [.5, .5], [.5, .65]], budgetBytes=(512 if offcenter else 384)*1024**2,
        depthStencilSnapshot=offcenter,expectedCaptureBytes=32*896*384*44 if offcenter else None,
        performanceBenchmark=False, scope='retained eye before water blend, after blend, and at native submission'))
    print(f'V{version} prepared: unchanged V{source_version} rendering; bounded upstream source diagnostic.')


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version',type=int,default=323);parser.add_argument('--source-version',type=int,default=322)
    parser.add_argument('--offcenter',action='store_true');args=parser.parse_args()
    main(args.version,args.source_version,args.offcenter)
