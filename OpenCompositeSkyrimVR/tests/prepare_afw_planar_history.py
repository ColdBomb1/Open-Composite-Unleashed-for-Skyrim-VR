"""Package continuous-plane depth reconstruction; no game files are changed."""
import subprocess
from prepare_afw_direct_edges import ART, INPUT, SHADERS, read, write, sha
from prepare_afw_paired_diagnostic import main as copy_programs


def main():
    version = 328
    copy_programs(version, 325)
    out = ART / f'v{version}-direct-render-benchmark'
    manifest = read(out / 'warp-programs.json')
    compiler = INPUT / 'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    for name, key, macros in [
        ('plane-history', 'historyPrimaryWorld', dict(AFW_WORLD_PHASE='1', AFW_HISTORY_PRIMARY='1',
            AFW_MATERIAL_MOTION='1', AFW_HISTORY_CUBIC='0.5', AFW_HISTORY_DETAIL_GATE='1')),
        ('plane-current', 'historySecondaryWorld', dict(AFW_WORLD_PHASE='0', AFW_CURRENT_SECONDARY='1')),
    ]:
        job = out / f'{name}.json'
        write(job, dict(compileSource=str(SHADERS), entries=['GatherSeeds'], macros=macros))
        with (out / f'{name}.txt').open('w') as log:
            subprocess.run([str(compiler), 'hardware', str(job), str(out / name)],
                check=True, stdout=log, stderr=subprocess.STDOUT)
        manifest[key][1] = read(out / name / 'programs.json')[0]
    write(out / 'warp-programs.json', manifest)
    tests = read(out / 'water-tests.json')
    tests.update(worldPrograms=manifest, planarHistory=True)
    write(out / 'water-tests.json', tests)
    write(out / 'program-preparation.json', dict(passed=True, sourceVersion=325,
        allShadersUnchanged=False, changedStages=['history gather', 'current gather'],
        addedTextures=0, addedDispatches=0, nativeRenderingUnchanged=True,
        sources={str(SHADERS / name): sha(SHADERS / name) for name in ('mesh.hlsl', 'gather.hlsl')},
        policy='Bilinear depth and color on a proven local plane; retain visibility, motion, player and discontinuity guards.'))
    print('V328 continuous-plane programs packaged; no game files changed.')


if __name__ == '__main__':
    main()
