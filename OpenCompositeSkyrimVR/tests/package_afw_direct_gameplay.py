"""Package verified AFW selector/warp programs for continuous gameplay.

Does not install files, change settings, launch Skyrim, or arm a capture.
Only the shader bytes referenced by the runtime manifests are included. Old
compiler/source receipts remain provenance, not a request to load old DLLs.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def package(programs, warp_programs, input_dll, output):
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    (output / 'programs').mkdir()
    packed = {}

    def copy(item):
        source = Path(item['path'])
        actual = digest(source)
        if actual != item['sha256']:
            raise ValueError(f'Shader identity mismatch: {source}')
        if actual not in packed:
            target = output / 'programs' / f'{len(packed):03}-{actual[:12]}.dxbc'
            shutil.copy2(source, target)
            if digest(target) != actual:
                raise ValueError('Packaged shader mismatch')
            packed[actual] = target
        item['path'] = str(packed[actual])

    def walk(value):
        if isinstance(value, dict):
            if 'path' in value and 'sha256' in value:
                copy(value)
            else:
                for child in value.values():
                    walk(child)
        elif isinstance(value, list):
            for child in value:
                walk(child)

    selectors = json.loads(programs.read_text(encoding='utf-8-sig'))
    warp = json.loads(warp_programs.read_text(encoding='utf-8-sig'))
    if selectors['kind'] != 'native_coordinate_direct_selectors' or not selectors['passed']:
        raise ValueError('Unqualified selector receipt')
    for program in selectors['programs']:
        copy(program['original'])
        if len(program['cameras']) != 2:
            raise ValueError('Both physical eyes required')
        for camera in program['cameras']:
            copy(camera)
    walk(warp)
    direct = output / 'direct-programs.json'
    finished = output / 'warp-programs.json'
    write(direct, selectors)
    write(finished, warp)
    binary = output / 'OpenCompositeInput.dll'
    shutil.copy2(input_dll, binary)
    if digest(binary) != digest(input_dll):
        raise ValueError('Input DLL copy mismatch')
    request = output / 'AFWDirectStereo.request'
    write(request, dict(kind='continuous_gameplay', output=str(output / 'runtime'),
                        programs=dict(path=str(direct), sha256=digest(direct)),
                        warpPrograms=dict(path=str(finished), sha256=digest(finished))))
    paths = [*packed.values(), direct, finished, binary, request]
    write(output / 'package.json', dict(
        kind='afw_direct_continuous_gameplay', installed=False,
        selectorSource=dict(path=str(programs), sha256=digest(programs)),
        warpSource=dict(path=str(warp_programs), sha256=digest(warp_programs)),
        files=[dict(path=str(p), sha256=digest(p), bytes=p.stat().st_size) for p in paths]))
    return dict(output=str(output), shaderFiles=len(packed), bytes=sum(p.stat().st_size for p in paths),
                inputSHA256=digest(binary), installed=False)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--programs', type=Path, required=True)
    parser.add_argument('--warp-programs', type=Path, required=True)
    parser.add_argument('--input-dll', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(package(args.programs, args.warp_programs, args.input_dll, args.output), indent=2))
