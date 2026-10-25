"""Prepare an offline high-resolution MV trial from full-frame replay jobs.

The source motion must already be native total, UV-scaled, jitter-cancelled motion
without custom dilation. This script does not reconstruct that source. Nearest
sample expansion cannot recover missing geometry; it only changes the spatial
resolution at which we perform nearest-depth dilation. Color/depth stay intact.
No live configuration changes. Use the direct-highmv GPU replay variant.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shlex

import numpy as np

from prepare_branch_motion_replay import dilate
from prepare_temporal_motion_probe import camera_motion, load
from probe_npc_motion_footprint import save


def prepare(source, destination, radius, from_capture_raw=False, sky_extension=False, export_native=False):
    destination.mkdir(parents=True, exist_ok=True)
    lines = source.read_text().splitlines()
    if lines[0] != 'OCU_NATIVE_REPLAY 2 1':
        raise ValueError('This direct SDK probe requires Balanced jobs')
    jobs = [lines[0]]
    native_jobs = [lines[0]]
    previous = [None, None]
    nonfinite = []
    for line in lines[1:]:
        row = shlex.split(line)
        if len(row) != 21:
            raise ValueError('Invalid replay record')
        frame, eye, w, h, ow, oh = map(int, row[:6])
        if int(row[15]) or list(map(float, row[12:14])) != [w, h]:
            raise ValueError('Requires unjittered per-eye UV native motion')
        color, depth, motion = [load(Path(row[n])) for n in (16, 17, 18)]
        if any(a.shape[:2] != (h, w) for a in (color, depth, motion)):
            raise ValueError('ROI or mismatched input: never pad cropped captures')
        if motion.shape[2] != 2 or not np.isfinite(motion).all():
            raise ValueError('Invalid source motion')
        if from_capture_raw:
            metadata = json.loads(Path(row[16]).with_name(f'eye-{eye}.json').read_text())['dispatch']
            if metadata.get('legacyDlssInputs') or 'rasterJitterPixels' not in metadata:
                raise ValueError('Native reconstruction requires modern explicit raster jitter')
            if frame:
                if previous[eye] is None:
                    raise ValueError('Missing prior eye metadata')
                raw = load(Path(row[19]))
                if raw.shape != motion.shape:
                    raise ValueError('Raw motion dimensions mismatch')
                delta = (np.array(previous[eye]['rasterJitterPixels'], dtype='f4')
                         - np.array(metadata['rasterJitterPixels'], dtype='f4')) / np.array([w, h], dtype='f4')
                motion = (raw.astype('f4')-delta).astype('<f2')
                bad = ~np.isfinite(raw).all(-1)
                if bad.any():
                    motion[bad] = camera_motion(metadata, previous[eye], depth[:, :, 0])[bad]
                nonfinite.append(dict(frame=frame, eye=eye, fallbackPixels=int(bad.sum())))
            previous[eye] = metadata
        ix = np.minimum(((np.arange(ow)+.5)*w/ow).astype(int), w-1)
        iy = np.minimum(((np.arange(oh)+.5)*h/oh).astype(int), h-1)
        # Both textures occupy the same normalized raster coordinates. The
        # motion values exclude jitter; sample locations retain raster jitter.
        high_depth = np.asarray(depth[:, :, 0])[iy[:, None], ix[None, :]]
        high_motion = np.asarray(motion)[iy[:, None], ix[None, :]]
        result = dilate(high_depth, high_motion, radius)
        if sky_extension:
            if radius != 1:
                raise ValueError('Sky extension requires tight radius-one baseline')
            from probe_thin_sky_motion import sky_extend_sparse
            result = sky_extend_sparse(high_depth, high_motion, 4, result)
        if export_native:
            native_path = destination/f'native-{frame:03}-eye-{eye}.afwtex'
            save(native_path, np.asarray(motion), 34)
            native_row = row.copy()
            native_row[18] = native_path.resolve().as_posix()
            native_jobs.append(' '.join(native_row[:16])+' '+' '.join('"'+v+'"' for v in native_row[16:]))
        path = (destination/f'frame-{frame:03}-eye-{eye}.afwtex').resolve()
        save(path, result, 34)
        row[12:14] = map(str, [ow, oh])
        row[18] = path.as_posix()
        jobs.append(' '.join(row[:16])+' '+' '.join('"'+v+'"' for v in row[16:]))
        print(f'Prepared high-resolution motion: frame {frame}, eye {eye}', flush=True)
    (destination/'jobs.txt').write_text('\n'.join(jobs)+'\n')
    if export_native:
        (destination/'native-jobs.txt').write_text('\n'.join(native_jobs)+'\n')
    (destination/'provenance.json').write_text(json.dumps(dict(
        source=str(source.resolve()), sourceSha256=hashlib.sha256(source.read_bytes()).hexdigest(),
        sourceContract=('Reconstructed from raw native UV motion minus raster jitter delta; '
                        'first frame retains captured motion, prior jitter unavailable'
                        if from_capture_raw else 'Caller supplies undilated, jitter-cancelled native UV motion'),
        cameraFallbackCounts=nonfinite,
        mapping='Nearest render sample at matching normalized raster coordinate',
        dilationRadiusOutputPixels=radius, sdkVariant='direct-highmv',
        skyOnlyRadiusOutputPixels=4 if sky_extension else 0,
        colorAndDepthUnchanged=True, opaqueInitialHistory='unavailable; fresh reset',
        qualityWarning='No ground truth for captured game output; differences are not quality scores'), indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    parser.add_argument('--radius', type=int, choices=[1, 2], default=1)
    parser.add_argument('--from-capture-raw', action='store_true',
                        help='Reconstruct undilated native motion from modern capture metadata')
    parser.add_argument('--sky-extension', action='store_true')
    parser.add_argument('--export-native', action='store_true')
    args = parser.parse_args()
    prepare(args.source, args.destination, args.radius, args.from_capture_raw, args.sky_extension, args.export_native)
