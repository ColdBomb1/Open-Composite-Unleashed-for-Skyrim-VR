"""Past-only background recovery using previously observed clear surfaces.

Offline feasibility probe. Searches retained frames for a stable same-world
background seen before the latest occlusion. This intentionally expensive
search is not a proposed production implementation or a private DLSS reset.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from probe_causal_npc_recovery import CausalRecovery, linear, project, regions, taps
from prepare_temporal_motion_probe import load
from probe_npc_motion_footprint import save
from check_temporal_image_alignment import sample
from validate_native_temporal_capture import validate


class CachedRecovery(CausalRecovery):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.frames = []

    def step(self, m, color, depth, raw, output):
        if m['reset']:
            self.frames.clear()
        _, masks = super().step(m, color, depth, raw, output)
        rx, ry, width, height = self.region
        patch = output[ry:ry+height, rx:rx+width, :3].astype('f4')
        result = patch.copy()
        found = np.zeros((height, width), dtype=bool)
        yy, xx = np.nonzero(masks['strength'] > 0)
        rw, rh = m['renderSize']
        ow, oh = m['outputSize']
        _, (ox, oy, _, _) = regions(m)
        ux = (xx+rx+ox+.5)/ow+m['rasterJitterPixels'][0]/rw
        uy = (yy+ry+oy+.5)/oh+m['rasterJitterPixels'][1]/rh
        z = self.previous['center'][yy, xx]
        count = np.zeros(xx.shape, dtype='i4')
        total = np.zeros((xx.size, 3), dtype='f4')
        lo = np.full_like(total, 255)
        hi = np.zeros_like(total)
        accepted = np.zeros(xx.shape, dtype=bool)
        reference = np.zeros_like(total)
        # Skip the most recent eight frames, which can contain the same wake.
        # Accepted observations must form eight consecutive depth/motion/color
        # consistent frames, never a future or hand-selected background image.
        for distance, old in enumerate(reversed(self.frames), 1):
            if distance <= 8:
                continue
            if accepted.all():
                break
            om = old['meta']
            to_old = dict(m, previousVP=om['currentVP'], previousOrigin=om['currentOrigin'])
            bx, by, bz, forward = project(ux, uy, z, to_old)
            oldz, residual, _, _, support = taps(bx, by, om, old['depth'], old['raw'])
            expected = linear(bz, om)
            clear = support&forward&np.all(np.abs(linear(oldz, om)-expected) < expected*.01, axis=0)
            # Do not reuse observations made after the current disocclusion,
            # even if an older wake already satisfies the stability test.
            clear &= distance > masks['age'][yy, xx]
            clear &= np.all(residual < .05, axis=0)
            _, (oldx, oldy, oldw, oldh) = regions(om)
            px = (bx-om['rasterJitterPixels'][0]/rw)*ow-.5-oldx
            py = (by-om['rasterJitterPixels'][1]/rh)*oh-.5-oldy
            clear &= (px >= 0)&(py >= 0)&(px < oldw-1)&(py < oldh-1)
            rgb = np.stack([sample(old['output'][..., c], px, py) for c in range(3)], -1)
            nlo, nhi = np.minimum(lo, rgb), np.maximum(hi, rgb)
            stable = np.max(nhi-nlo, -1) <= 8
            keep = clear&((count == 0)|stable)&~accepted
            restart = clear&~stable&~accepted
            count = np.where(keep, count+1, np.where(restart, 1, 0))
            total = np.where(keep[:, None], total+rgb, np.where(restart[:, None], rgb, 0))
            lo = np.where(keep[:, None], nlo, np.where(restart[:, None], rgb, 255))
            hi = np.where(keep[:, None], nhi, np.where(restart[:, None], rgb, 0))
            new = (count >= 8)&~accepted
            reference[new] = total[new]/count[new, None]
            accepted |= new
        # Current color must still be compatible with the cached surface.
        # This bounds stale lighting and animated texture changes without
        # pretending the current low-resolution bilinear sample is ground truth.
        _, _, weights, colors, supported = taps(ux, uy, m, depth, raw, color)
        fresh = (colors*weights[..., None]).sum(0)
        accepted &= supported&(np.max(np.abs(fresh-reference), -1) < 35)
        weight = masks['strength'][yy, xx]*accepted
        result[yy, xx] += (reference-patch[yy, xx])*weight[:, None]
        found[yy, xx] = accepted
        masks['cacheFound'] = found
        masks['changed'] = np.max(np.abs(result-patch), -1) >= .5
        self.frames.append(dict(meta=m, depth=depth, raw=raw, output=output))
        self.frames = self.frames[-128:]
        return result, masks


def run(source, destination, region, limit=None):
    validation = validate(source, allow_roi=True)
    destination.mkdir(parents=True, exist_ok=True)
    rows = []
    for eye in [0, 1]:
        probe = CachedRecovery(region, mode='fresh-history', persistent_mask=True,
                               soft_depth=True, lifetime=16, protect_foreground=True)
        for f, folder in enumerate(sorted(source.glob('frame-*'))[:limit]):
            m = json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
            if m['depthInverted'] or m['legacyDlssInputs']:
                raise ValueError('Requires reviewed standard native inputs')
            data = [load(folder/f'eye-{eye}-{kind}.afwtex') for kind in ['color', 'depth', 'raw_motion', 'output']]
            result, masks = probe.step(m, data[0], data[1][..., 0], data[2], data[3])
            rgba = np.full((*result.shape[:2], 4), 255, dtype='u1')
            rgba[..., :3] = np.rint(np.clip(result, 0, 255)).astype('u1')
            save(destination/f'frame-{f:03}-eye-{eye}.afwtex', rgba, 28)
            np.savez_compressed(destination/f'masks-{f:03}-eye-{eye}.npz', **masks)
            rows.append(dict(frame=f, eye=eye, changed=int(masks['changed'].sum()),
                             cacheFound=int(masks['cacheFound'].sum())))
    report = dict(description=__doc__, source=str(source.resolve()), region=region,
                  validation=validation, rows=rows, stableFrames=8, skipFrames=8,
                  cacheColorRange=8, currentColorTolerance=35, lifetime=16)
    (destination/'causal-probe.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(dict(changed=sum(r['changed'] for r in rows),
                         cacheFound=sum(r['cacheFound'] for r in rows))))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    p.add_argument('--region', type=int, nargs=4, required=True)
    p.add_argument('--max-frames', type=int)
    a = p.parse_args()
    run(a.source, a.destination, a.region, a.max_frames)
