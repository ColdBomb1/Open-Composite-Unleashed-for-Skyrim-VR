"""V331: parallelize water-motion candidates while retaining the accepted renderer."""
import subprocess
from prepare_afw_direct_edges import ART, INPUT, SHADERS, read, write, sha
from prepare_afw_paired_diagnostic import main as copy_programs


def main():
    copy_programs(331, 330)
    out = ART/'v331-direct-render-benchmark'
    manifest = read(out/'warp-programs.json')
    reference = manifest['materialMotion']
    source = SHADERS/'material-motion-cooperative.hlsl'
    job = out/'cooperative-material.json'
    write(job, dict(compileFile=str(source), entries=['main'],
                    macros=dict(AFW_MATERIAL_TAP_SPACING='3', AFW_MATERIAL_CORRELATION='1')))
    with (out/'cooperative-material.log').open('w') as log:
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'), 'hardware',
                        str(job), str(out/'cooperative-material')], check=True, stdout=log, stderr=subprocess.STDOUT)
    manifest['materialMotion'] = read(out/'cooperative-material/programs.json')[0]
    manifest['cooperativeMaterial'] = True
    write(out/'warp-programs.json', manifest)
    test = read(out/'water-tests.json')
    test.update(worldPrograms=manifest, materialMotion=manifest['materialMotion'], referenceMaterialMotion=reference)
    write(out/'water-tests.json', test)
    background = read(ART/'v330-direct-render-benchmark/background-tests.json')
    background['candidatePrograms'] = manifest
    write(out/'background-tests.json', background)
    write(out/'program-preparation.json', dict(passed=True, sourceVersion=330, sourceSHA256=sha(source),
          changedStages=['material motion patch validation and candidate search scheduling'],
          newTextures=0, newDispatches=0, fieldStride=16, fieldFormat='RGBA16F',
          unchanged=['search candidates', 'depth/player/water guards', 'search tie-breaking',
                     'world reconstruction', 'water correction', 'player raster', 'UI composition',
                     'native rendering', 'resolution']))
    print('V331 prepared: cooperative water-motion shader; all other V330 shader bytes preserved.')


if __name__ == '__main__':
    main()
