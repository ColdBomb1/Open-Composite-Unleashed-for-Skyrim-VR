"""Derive isolated motion experiments from a passive capture; never edit inputs.

camera: depth/matrices only, removes all independent object motion deliberately.
dilate5: the former application's exact 5x5 nearest-depth selection over current
processed motion. This does not reproduce the entire original deployment.
Both preserve captured color, depth, jitter, dimensions, model and quality hint.
native/native-dilate5 reconstruct the current native-authoritative shader from
raw motion, with camera fallback only for nonfinite vectors, then optionally
apply the former 5x5 dilation. Frame zero uses captured motion because its prior
jitter is unknown; all replay variants start with a history reset.
"normal" means the captured processed motion, not necessarily native-authoritative
motion. If the source was captured with actorMV=false, reconstruct native motion
from raw_motion and recorded jitter deltas before using it as a native reference.
"""
import argparse
import json
from pathlib import Path
import struct

import numpy as np
from prepare_native_temporal_replay import prepare
from validate_native_temporal_capture import texture


def load(path):
    (w, h), fmt = texture(path)
    dtype, channels = {28: ('u1', 4), 34: ('<f2', 2), 41: ('<f4', 1)}[fmt]
    return np.memmap(path, mode='r', offset=36, dtype=dtype, shape=(h, w, channels))


def camera_motion(meta, previous, depth):
    w, h = meta['renderSize']
    current = np.array(meta['currentVP']).reshape(4, 4).T
    old = np.array(meta['previousVP']).reshape(4, 4).T
    shift = np.eye(4)
    shift[:3, 3] = np.array(meta['currentOrigin']) - meta['previousOrigin']
    transform = old @ shift @ np.linalg.inv(current)
    jitter = (np.array(previous.get('rasterJitterPixels', previous['jitterPixels']))
              - meta.get('rasterJitterPixels', meta['jitterPixels'])) / [w, h]
    result = np.empty((h, w, 2), dtype='<f2')
    for start in range(0, h, 128):
        end = min(start + 128, h)
        y, x = np.mgrid[start:end, :w]
        z = np.asarray(depth[start:end], dtype=np.float64)
        uv = np.stack([(x + .5) / w, (y + .5) / h])
        v = np.stack([uv[0] * 2 - 1, 1 - uv[1] * 2, z, np.ones_like(z)])
        t = (transform @ v.reshape(4, -1)).reshape(v.shape)
        valid = np.isfinite(z) & (z >= 0) & (z <= 1) & np.isfinite(t).all(0) & (t[3] > 1e-6)
        with np.errstate(divide='ignore', invalid='ignore'):
            flow = np.stack([t[0] / t[3] * .5 + .5, .5 - t[1] / t[3] * .5]) - uv
        flow = np.moveaxis(flow, 0, -1) - jitter
        result[start:end] = np.where(valid[:, :, None], flow, 0).astype('<f2')
    return result


def dilate5(depth, motion):
    # Match CS_MVDilate: initial depth 1, center coordinate, dy/dx=-2..2,
    # clamped coordinates, and strictly-less comparison (including tie order).
    h, w = depth.shape
    result = np.asarray(motion).copy()
    columns = np.arange(w)
    for start in range(0, h, 128):
        end = min(start + 128, h)
        rows = np.arange(start, end)
        best = np.ones((end - start, w), dtype=np.float32)
        block = result[start:end]
        for dy in range(-2, 3):
            iy = np.clip(rows + dy, 0, h - 1)[:, None]
            for dx in range(-2, 3):
                ix = np.clip(columns + dx, 0, w - 1)[None, :]
                z = depth[iy, ix]
                use = z < best
                np.copyto(best, z, where=use)
                np.copyto(block, motion[iy, ix], where=use[:, :, None])
    return result


def run(source, output):
    source = source.resolve()
    output.mkdir(parents=True, exist_ok=True)
    prepare(source, output / 'normal-jobs.txt')
    normal = (output / 'normal-jobs.txt').read_text()
    jobs = dict(camera=normal, dilate5=normal, native=normal, **{'native-dilate5': normal})
    for mode in jobs:
        (output / mode).mkdir(exist_ok=True)
    frames = json.loads((source / 'sequence_manifest.json').read_text())['frames']
    previous = [None, None]
    statistics = []
    for frame, entry in enumerate(frames):
        folder = source / entry['folder']
        for eye in range(2):
            meta = json.loads((folder / f'eye-{eye}.json').read_text())['dispatch']
            w, h = meta['renderSize']
            depth = load(folder / f'eye-{eye}-depth.afwtex')[:, :, 0]
            motion = load(folder / f'eye-{eye}-motion.afwtex')
            raw = load(folder / f'eye-{eye}-raw_motion.afwtex')
            # First dispatch resets history. Previous raster jitter is unavailable
            # for frame zero, so retain its captured motion in this experiment.
            camera = camera_motion(meta, previous[eye], depth) if frame else np.asarray(motion).copy()
            if frame:
                jitter = (np.array(previous[eye]['jitterPixels']) - meta['jitterPixels']) / [w, h]
                native = np.where(np.isfinite(raw).all(axis=-1, keepdims=True),
                                  np.asarray(raw, dtype=np.float32) - jitter, camera).astype('<f2')
            else:
                native = np.asarray(motion).copy()
            previous[eye] = meta
            values = dict(camera=camera, dilate5=dilate5(depth, motion), native=native,
                          **{'native-dilate5': dilate5(depth, native)})
            valid = (depth[::4, ::4] > .1) & (depth[::4, ::4] < .99995)
            sampled_raw = np.asarray(raw[::4, ::4], dtype=np.float64)
            delta = (camera[::4, ::4].astype(np.float32) - motion[::4, ::4]) * [w, h]
            stats = dict(frame=frame, eye=eye, sampledPixels=int(valid.sum()),
                nearZeroRawFraction=float((np.sum(sampled_raw ** 2, axis=-1)[valid] <= 1e-10).mean()),
                cameraDifferencePixels=np.percentile(np.linalg.norm(delta, axis=-1)[valid], [50, 95, 99]).tolist(),
                nativeDifferencePixels=np.percentile(np.linalg.norm(
                    (native[::4, ::4].astype(np.float32) - motion[::4, ::4]) * [w, h], axis=-1)[valid], [50, 95, 99]).tolist(),
                dilatedDifferentFraction=float(np.any(values['dilate5'] != motion, axis=-1).mean()))
            statistics.append(stats)
            for mode, data in values.items():
                path = (output / mode / f'frame{frame}-eye{eye}.afwtex').resolve()
                with path.open('wb') as f:
                    f.write(struct.pack('<8s7I', b'AFWTEX1\0', 1, 36, w, h, 34, 4, w * 4))
                    f.write(data.tobytes())
                original = (folder / f'eye-{eye}-motion.afwtex').as_posix()
                jobs[mode] = jobs[mode].replace('"' + original + '"', '"' + path.as_posix() + '"')
            print(f'Prepared frame {frame}, eye {eye}', flush=True)
    for mode, text in jobs.items():
        (output / f'{mode}-jobs.txt').write_text(text)
    (output / 'motion-statistics.json').write_text(json.dumps(statistics, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    run(args.source, args.output)
