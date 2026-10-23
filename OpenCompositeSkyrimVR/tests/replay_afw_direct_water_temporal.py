"""Bounded V315 recorded-source check; the native target is score-only."""
import json
import subprocess
import numpy as np
from prepare_afw_direct_water_temporal import OUT
from prepare_afw_direct_edges import ART, INPUT, read, write, sha


def main():
    pair = read(ART/'v288-water-color-disparity/coherent-recorded.json')['frames']
    old, current = pair
    assert old['frame']+1 == current['frame'] and old['eye'] == 1-current['eye']
    runtime = ART/'v286-water-refraction-evidence/runtime/48920-93625156'
    cameras = {}
    for line in (runtime/'compact-scene.jsonl').open():
        e = json.loads(line)
        if e.get('event') == 'finished_frame_warp' and e.get('frame') in (old['frame'], current['frame']):
            cameras[e['frame']] = e['camera']['cameras']
    a = cameras[old['frame']][old['eye']]
    b = cameras[current['frame']][old['eye']]
    matrix = lambda values: np.array(values, dtype=np.float64).reshape(4, 4).T
    avp = matrix(a['vp'])
    shift = np.eye(4);shift[:3, 3] = np.array(a['origin'])-b['origin']
    transform = matrix(b['vp']) @ shift @ np.linalg.inv(avp)
    shift[:3, 3] = np.array(a['origin'])-a['previousOrigin']
    camera_motion = matrix(a['previousVP']) @ shift @ np.linalg.inv(avp)
    projection = avp @ np.linalg.inv(matrix(a['view']))
    def file(path):
        return dict(path=str(path.resolve()), sha256=sha(path))
    current['history'] = dict(color=old['world'], depth=old['depth'], water=old['mask'],
        motion=file(runtime/f"finished-frames/{old['frame']}-eye{old['eye']}-motion.bin"),
        player=file(runtime/f"player-frames/{old['frame']}-source-mask.bin"),
        transform=transform.reshape(-1).tolist(), inverse=np.linalg.inv(transform).reshape(-1).tolist(),
        cameraMotion=[*camera_motion.reshape(-1), projection[2, 2]/projection[3, 2], 0, 0, 0])
    manifest = read(OUT/'warp-programs.json')
    job = dict(program=manifest['waterTemporal'], worldPrograms=manifest, reconstructCurrent=True, frames=[current])
    write(OUT/'recorded-water.json', job)
    destination = OUT/'recorded-water';destination.mkdir(exist_ok=True)
    with (destination/'execution.txt').open('w') as log:
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWaterTests.exe'), 'hardware',
                        str(OUT/'recorded-water.json'), str(destination)], check=True, stdout=log, stderr=subprocess.STDOUT)
    w, h = current['width'], current['height']
    def image(path):
        return np.fromfile(path, np.uint8).reshape(h, w, 4)
    reference, candidate = [image(destination/n) for n in ('reference.bin', 'candidate.bin')]
    native = image(current['native']['path'])  # never passed as a shader input
    change = np.any(reference[:, :, :3] != candidate[:, :, :3], axis=2)
    valid = change & (candidate[:, :, 3] == 255)
    error = lambda rgb, mask: float(np.abs(rgb[:, :, :3].astype(np.float32)-native[:, :, :3])[mask].mean()) if mask.any() else None
    result = dict(passed=read(destination/'result.json')['frames'][0]['passed'], changedPixels=int(change.sum()),
                  fullConfidenceChangedPixels=int(valid.sum()),
                  referenceNativeMAE=error(reference, valid), candidateNativeMAE=error(candidate, valid),
                  inputPair=[old['frame'], current['frame']], nativeTargetScoreOnly=True,
                  limitation='One captured pair with pause; assesses color reprojection, not live history age or general water quality.')
    write(destination/'comparison.json', result)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
