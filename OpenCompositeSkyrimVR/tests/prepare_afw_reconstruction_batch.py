"""V332 combines cooperative water matching and smaller reconstruction shaders."""
import subprocess
from prepare_afw_direct_edges import ART, INPUT, SHADERS, read, write, sha
from prepare_afw_paired_diagnostic import main as copy_programs


def main():
    copy_programs(332, 331)
    out = ART/'v332-direct-render-benchmark'
    manifest = read(out/'warp-programs.json')
    for name, key, macros in [
        ('loop-history', 'historyPrimaryWorld', dict(AFW_WORLD_PHASE='1', AFW_HISTORY_PRIMARY='1',
            AFW_MATERIAL_MOTION='1', AFW_HISTORY_CUBIC='0.5', AFW_HISTORY_DETAIL_GATE='1')),
        ('loop-current', 'historySecondaryWorld', dict(AFW_WORLD_PHASE='0', AFW_CURRENT_SECONDARY='1'))]:
        macros.update(AFW_CACHE_USABILITY='1', AFW_GATHER_CACHED_USABILITY='1',
                      AFW_LOOP_GATHER_REFINEMENT='1', AFW_LOOP_GATHER_ROWS='1')
        job = out/(name+'.json')
        write(job, dict(compileSource=str(SHADERS), entries=['GatherSeeds'], macros=macros))
        with (out/(name+'.log')).open('w') as log:
            subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'), 'hardware',
                            str(job), str(out/name)], check=True, stdout=log, stderr=subprocess.STDOUT)
        manifest[key][1] = read(out/name/'programs.json')[0]
    write(out/'warp-programs.json', manifest)
    test = read(out/'water-tests.json')
    test['worldPrograms'] = manifest
    write(out/'water-tests.json', test)
    background = read(ART/'v331-direct-render-benchmark/background-tests.json')
    background['candidatePrograms'] = manifest
    write(out/'background-tests.json', background)
    write(out/'program-preparation.json', dict(passed=True, sourceVersion=331, lastLiveVersion=330,
          sources={str(SHADERS/n):sha(SHADERS/n) for n in ('mesh.hlsl', 'gather.hlsl', 'material-motion-cooperative.hlsl')},
          combinedChanges=['cooperative material matching from V331', 'looped historical gather refinement and rows',
                           'looped current-eye gather refinement and rows'],
          newTextures=0, newDispatches=0, nativeRenderingChanged=False,
          unchanged=['image resolution', 'sample positions', 'filter weights', 'depth/motion/player guards',
                     'candidate order', 'UI composition', 'native rendering']))
    print('V332 prepared: combined performance batch; no game files changed.')


if __name__ == '__main__':
    main()
