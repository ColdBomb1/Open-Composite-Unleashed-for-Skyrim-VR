"""Check raster correspondence around one reviewed branch tip, not whole foliage.

Camera-project a reference 3D point to locate each patch; select foreground
samples touching sky. Binary alpha testing and subpixel coverage make this a
photometric diagnostic, not proof of exact wind or tip motion.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from prepare_temporal_motion_probe import load
from check_temporal_image_alignment import sample
from analyze_npc_full_inputs import metadata, project


def run(root, destination):
    if root.name != 'Native-20261024-130739-370918671':
        raise ValueError('Review branch location before using another scene')
    ref = metadata(root, 21, 0)
    w, h = ref['renderSize']
    ow, oh = ref['outputSize']
    # Tip of the upper snow-covered branch in the existing left-tip montage.
    center = (np.array([995., 1620.])+.5)*[w/ow, h/oh]-.5+ref['rasterJitterPixels']
    depth = load(root/'frame-021/eye-0-depth.afwtex')[:, :, 0]
    y, x = np.mgrid[int(center[1])-20:int(center[1])+21, int(center[0])-20:int(center[0])+21]
    valid = depth[y, x] < .99999
    distance = np.where(valid, (x-center[0])**2+(y-center[1])**2, np.inf)
    if not np.isfinite(distance).any():
        raise ValueError('No foreground near reviewed tip')
    index = np.unravel_index(distance.argmin(), distance.shape)
    rx, ry = float(x[index]), float(y[index])
    rz = float(depth[int(ry), int(rx)])
    rows = []
    for frame in [1, 7, 14, 21]:
        m, old = metadata(root, frame, 0), metadata(root, frame-1, 0)
        px, py = project(ref, m, np.array(rx), np.array(ry), np.array(rz))
        y, x = np.mgrid[int(py)-30:int(py)+31, int(px)-30:int(px)+31]
        folder = root/f'frame-{frame:03}'
        z = load(folder/'eye-0-depth.afwtex')[:, :, 0]
        near_sky = np.zeros(x.shape, dtype=bool)
        for dy in [-1, 0, 1]:
            for dx in [-1, 0, 1]:
                near_sky |= z[y+dy, x+dx] == 1
        select = near_sky&(z[y, x] > .98)&(z[y, x] < .99999)
        xs, ys = x[select], y[select]
        raw = load(folder/'eye-0-raw_motion.afwtex')[ys, xs].astype('f4')*[w, h]
        cx, cy = project(m, old, xs, ys, z[ys, xs])
        residual = np.linalg.norm(raw-np.stack([cx-xs, cy-ys], -1), axis=-1)
        nx, ny = xs+raw[:, 0], ys+raw[:, 1]
        current = load(folder/'eye-0-color.afwtex')[:, :, :3].astype('f4').mean(-1)[ys, xs]
        previous = load(root/f'frame-{frame-1:03}/eye-0-color.afwtex')[:, :, :3].astype('f4').mean(-1)
        def cost(a, b):
            return float(np.minimum(np.abs(sample(previous, a, b)-current), 50).mean())
        scores = [(cost(nx+dx, ny+dy), float(dx), float(dy))
            for dy in np.arange(-1, 1.01, .125) for dx in np.arange(-1, 1.01, .125)]
        rows.append(dict(frame=frame, eye=0, patchCenterInput=[float(px), float(py)],
            samples=len(xs), rawVsCameraP50P99Max=np.percentile(residual, [50, 99, 100]).tolist(),
            nativeCost=cost(nx, ny), cameraCost=cost(cx, cy), bestExtraOffset=min(scores)))
    destination.mkdir(parents=True, exist_ok=True)
    (destination/'branch-tip-motion.json').write_text(json.dumps(dict(description=__doc__,
        source=str(root.resolve()), referenceInput=[rx, ry, rz], rows=rows), indent=2))
    print(json.dumps(rows, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    run(args.source, args.destination)
