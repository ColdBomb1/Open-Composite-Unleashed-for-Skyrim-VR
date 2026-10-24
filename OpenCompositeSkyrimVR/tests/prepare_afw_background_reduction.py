"""V330: share background donor loads, preserving the V329 output equations."""
import re
import subprocess
from prepare_afw_direct_edges import ART, INPUT, SHADERS, read, write, sha
from prepare_afw_paired_diagnostic import main as copy_programs


def main():
    copy_programs(330, 329)
    out = ART/'v330-direct-render-benchmark'
    reference = read(out/'warp-programs.json')
    manifest = dict(reference)
    sources = {}

    def expand(name):
        path = SHADERS/name
        sources[str(path)] = sha(path)
        return re.sub(r'#include "([^"]+)"', lambda m: expand(m[1]), path.read_text())

    expanded = out/'background-reduction.hlsl'
    expanded.write_text(expand('world-background.hlsl'))
    compiler = INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    for key in ('background', 'edgeBackground'):
        macros = dict(AFW_COHERENT_REDUCTION='1')
        if key == 'edgeBackground':
            macros['AFW_EDGE_CONFIDENCE'] = '1'
        job = out/f'compile-{key}.json'
        write(job, dict(compileFile=str(expanded), entries=['Main'], macros=macros))
        with (out/f'compile-{key}.log').open('w') as log:
            subprocess.run([str(compiler), 'hardware', str(job), str(out/key)], check=True,
                           stdout=log, stderr=subprocess.STDOUT)
        manifest[key] = read(out/key/'programs.json')[0]
    write(out/'warp-programs.json', manifest)
    test = read(out/'water-tests.json')
    test['worldPrograms'] = manifest
    write(out/'water-tests.json', test)
    write(out/'background-tests.json', dict(backgroundReductionCases=True, debug=True,
          referencePrograms=reference, candidatePrograms=manifest))
    write(out/'program-preparation.json', dict(passed=True, sourceVersion=329, sources=sources,
          changedStages=['background hierarchy donor loading'], newTextures=0, newDispatches=0,
          unchanged=['world reconstruction', 'water correction', 'player raster', 'UI composition',
                     'native rendering', 'resolution', 'donor selection and accumulation order']))
    print('V330 prepared: two background shaders changed; all other V329 shader bytes preserved.')


if __name__ == '__main__':
    main()
