"""Replay retained private-eye player geometry against its exact finished frame."""
import json
from pathlib import Path
import subprocess
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v270-private-player'
PRIOR = BASE.parent / 'v269-retained-player'
SHADERS = ROOT / 'OpenCompositeSkyrimVR/tests/fixtures/finished-eye'


def read(path):
    return json.loads(path.read_text())


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n')


def invoke(args, log):
    with log.open('w') as stream:
        subprocess.run(list(map(str, args)), stdout=stream, stderr=subprocess.STDOUT, check=True)


def inputs():
    import numpy as np
    assert read(PRIOR / 'selected-eye-report.json')['complete']
    vertex = read(PRIOR/'saved-inputs.json')['frames'][0]['vertex']
    frames = []
    for runtime in (PRIOR / 'runtime').iterdir():
        if not runtime.is_dir() or not (runtime / 'compact-scene.jsonl').is_file():
            continue
        rows = [json.loads(line) for line in (runtime / 'compact-scene.jsonl').read_text().splitlines()]
        warps = {r['frame']: r for r in rows if r.get('event') == 'finished_frame_warp'}
        for row in rows:
            if row.get('event') != 'finished_player_geometry_files':
                continue
            frame = row['frame']; warp = warps[frame]
            def file(path):
                return dict(path=str(path), sha256=sha(path))
            entry = dict(frame=frame, eye=row['eye'], width=row['width'], height=row['height'],
                         geometry=file(runtime / 'player-geometry' / row['file']), ranges=row['draws'],
                         cameras=warp['camera']['cameras'])
            matches=[]
            for candidate in (runtime/'cpu-constants').glob('*.bin'):
                if candidate.stat().st_size != 1408:continue
                values=np.fromfile(candidate,dtype='<f4');equal=True
                for index,camera in enumerate(entry['cameras']):
                    vp=values[64+index*16:80+index*16].reshape(4,4).T.copy()
                    vp[:,2]*=np.float32(.9999979734420776)
                    equal &= np.array_equal(values[index*16:index*16+16].reshape(4,4).T.flatten(),camera['view'])
                    equal &= np.array_equal(vp.flatten(),camera['vp'])
                    equal &= np.array_equal(values[320+index*4:323+index*4],camera['origin'])
                if equal:matches.append(candidate)
            assert matches, ('camera upload missing',frame)
            entry.update(vertex=vertex,camera=file(matches[0]),minDepth=0.,maxDepth=.9999979734420776)
            for name in ('world', 'depth', 'motion'):
                entry[name] = file(runtime / 'finished-frames' / f'{frame}-eye{row["eye"]}-{name}.bin')
            for name, plane in (('warpColor', 'world'), ('warpDepth', 'depth')):
                entry[name] = file(runtime / 'warped-frames' / f'{frame}-eye{1-row["eye"]}-{plane}.bin')
            frames.append(entry)
    assert len(frames) == 2 and frames[1]['frame'] == frames[0]['frame'] + 1
    return frames


def compile():
    BASE.mkdir(exist_ok=True)
    binary = INPUT / 'build/vs/Release/OCUAFWFinishedPlayerTests.exe'
    write(BASE / 'compile.json', dict(compileSource=str(SHADERS)))
    invoke([binary, 'hardware', BASE / 'compile.json', BASE / 'shaders'], BASE / 'compile.txt')
    programs=read(BASE/'shaders/programs.json')
    sources=['player-geometry-stream.hlsl','player-geometry-mask.hlsl','player-geometry-color.hlsl','player-geometry-composite.hlsl']
    if len(programs)>4:sources += ['world-background.hlsl','world-background-sample.hlsl','geometry-gap-repair.hlsl']
    write(BASE/'shader-proof.json',dict(binarySHA256=sha(binary),programs=programs,
        sources={name:sha(SHADERS/name) for name in sources}))


def main():
    compile()
    binary = INPUT / 'build/vs/Release/OCUAFWFinishedPlayerTests.exe'
    write(BASE / 'saved-inputs.json', dict(programs=read(BASE / 'shaders/programs.json'),
          worldPrograms=read(PRIOR / 'scene-job.json')['finishedWarpPrograms'], frames=inputs()))
    invoke([binary, 'hardware', BASE / 'saved-inputs.json', BASE / 'hardware'], BASE / 'hardware.txt')
    validate(BASE / 'hardware', read(BASE / 'saved-inputs.json')['frames'])
    print(json.dumps(read(BASE / 'hardware/result.json'), indent=2))


def validate(folder, frames):
    import numpy as np
    from PIL import Image
    report = read(folder / 'result.json')
    assert report['passed'] and report['debugWarnings'] == 0 and len(report['files']) == len(frames)
    evidence=[]
    for frame, saved in zip(frames, report['files']):
        number, eye = frame['frame'], frame['eye']
        assert saved['frame'] == number and saved['sourceEye'] == eye
        assert saved['nativeTargetInputs'] == saved['additionalMaterialDraws'] == saved['uiInputs'] == 0
        assert saved['worldPlayerSeparated'] and not saved['postProcessingAfterWarp']
        for plane in saved['planes']:
            path=folder/plane['file']
            assert sha(path)==plane['sha256'] and path.stat().st_size==plane['bytes']
        for direct, connected in ((f'{number}-eye{eye}-mask.bin',f'{number}-source-mask.bin'),
                                  (f'{number}-eye{eye}-player-color.bin',f'{number}-player.bin')):
            assert sha(folder/direct)==sha(folder/connected), 'runtime connector differs from independent dispatch'
        color=np.fromfile(folder/f'{number}-combined.bin',dtype='u1').reshape(frame['height'],frame['width'],4)
        player=np.fromfile(folder/f'{number}-player.bin',dtype='u1').reshape(color.shape)
        Image.fromarray(color[:,:,:3]).resize((1100,1100)).save(folder/f'{number}-combined.png')
        Image.fromarray(player[:,:,:3]).resize((1100,1100)).save(folder/f'{number}-player.png')
        evidence.append(dict(frame=number,independentMaskExact=True,independentPlayerExact=True,
            combinedCovered=int(np.count_nonzero(color[:,:,3])),playerCovered=int(np.count_nonzero(player[:,:,3]))))
    write(folder/'validation.json',dict(passed=True,frames=evidence,sourceOnly=True,performanceMeasured=False))
    return evidence


def software():
    """Same geometry/camera with small derived images for the CPU D3D driver."""
    import numpy as np
    job=read(BASE/'private-player-inputs.json')
    folder=BASE/'small-player';folder.mkdir(exist_ok=True)
    for frame in job['frames']:
        old_width,old_height=frame['width'],frame['height']
        width,height=256,256
        xx=np.minimum(np.arange(width)*old_width//width,old_width-1)
        yy=np.minimum(np.arange(height)*old_height//height,old_height-1)
        for name in ('world','depth','motion','warpColor','warpDepth'):
            data=np.fromfile(frame[name]['path'],dtype='u1').reshape(old_height,old_width,4)
            path=folder/f'{frame["frame"]}-{name}.bin'
            data[yy[:,None],xx[None,:]].tofile(path)
            frame[name]=dict(path=str(path),sha256=sha(path))
        frame['width'],frame['height']=width,height
    write(BASE/'small-private-inputs.json',job)
    binary=INPUT/'build/vs/Release/OCUAFWFinishedPlayerTests.exe'
    invoke([binary,'warp',BASE/'small-private-inputs.json',BASE/'software'],BASE/'software.txt')
    validate(BASE/'software',job['frames'])


if __name__ == '__main__':
    main()
