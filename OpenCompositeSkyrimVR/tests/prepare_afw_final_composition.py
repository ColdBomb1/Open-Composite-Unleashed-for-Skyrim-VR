"""Fuse final player/world and UI composition into the submitted atlas."""
import re
import subprocess
from prepare_afw_direct_edges import ART, INPUT, SHADERS, read, write, sha
from prepare_afw_paired_diagnostic import main as copy_programs


def main():
    copy_programs(333, 332)
    out = ART/'v333-direct-render-benchmark'
    manifest = read(out/'warp-programs.json')
    sources = {}
    def expand(name):
        path = SHADERS/name
        sources[str(path)] = sha(path)
        return re.sub(r'#include "([^"]+)"', lambda m: expand(m[1]), path.read_text())
    expanded = out/'final-composition.hlsl'
    expanded.write_text(expand('player-geometry-composite.hlsl'))
    job = out/'compile-final.json'
    write(job, dict(compileFile=str(expanded), entries=['Main'], macros=dict(
        AFW_COMPOSE_UI='1', AFW_WORLD_BACKGROUND='1', AFW_REPAIR_GAPS='1',
        AFW_EDGE_CONFIDENCE='1', AFW_COMPOSE_PACKED='1')))
    with (out/'compile-final.log').open('w') as log:
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'), 'hardware',
                        str(job), str(out/'final-composition')], check=True, stdout=log, stderr=subprocess.STDOUT)
    manifest['finalComposePacked'] = read(out/'final-composition/programs.json')[0]
    write(out/'warp-programs.json', manifest)
    test = read(out/'water-tests.json'); test['worldPrograms'] = manifest
    write(out/'water-tests.json', test)
    background = read(ART/'v332-direct-render-benchmark/background-tests.json')
    background['candidatePrograms'] = manifest
    write(out/'background-tests.json', background)
    write(out/'program-preparation.json', dict(passed=True, sourceVersion=332, sources=sources,
        changedStages=['final player/world/UI composition'],
        eliminated=['full-resolution intermediate color write/read', 'unused final depth write', 'separate UI dispatch'],
        unchanged=['native rendering', 'resolution', 'world/water reconstruction', 'player raster',
                   'edge correction', 'RGBA8 intermediate quantization', 'UI blending equation']))
    print('V333 final composition candidate prepared; no game files changed.')


if __name__ == '__main__':
    main()
