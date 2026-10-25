"""Past-only offline output correction for independent-object disocclusion.

Does not alter DLSS inputs/history or implement a production shader. Each eye
has independent state; correction uses only the current and preceding capture
frames. Future references belong exclusively to the separate scoring script.
Coordinates are output-ROI-local; bounds checks reject missing capture support.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from prepare_temporal_motion_probe import load
from probe_npc_motion_footprint import save
from validate_native_temporal_capture import validate
from check_temporal_image_alignment import sample


def linear(z, m):
    near, far = m['nearZ'], m['farZ']
    return near*far/(far-np.asarray(z, dtype='f8')*(far-near))


def project(ux, uy, z, m):
    shift = np.eye(4)
    shift[:3, 3] = np.array(m['currentOrigin'])-m['previousOrigin']
    transform = (np.array(m['previousVP']).reshape(4, 4).T @ shift @
                 np.linalg.inv(np.array(m['currentVP']).reshape(4, 4).T))
    v = np.stack([ux*2-1, 1-uy*2, z, np.ones_like(z)])
    t = (transform@v.reshape(4, -1)).reshape(v.shape)
    return t[0]/t[3]*.5+.5, .5-t[1]/t[3]*.5, t[2]/t[3], t[3] > 0


def regions(m):
    rw, rh = m['renderSize']
    ow, oh = m['outputSize']
    r = m.get('captureRegions', {})
    return r.get('input', [0, 0, rw, rh]), r.get('output', [0, 0, ow, oh])


def taps(ux, uy, m, depth, motion, color=None):
    rw, rh = m['renderSize']
    ow, oh = m['outputSize']
    (ix, iy, iw, ih), _ = regions(m)
    px, py = ux*rw-.5-ix, uy*rh-.5-iy
    x, y = np.floor(px).astype(int), np.floor(py).astype(int)
    valid = (x >= 0)&(y >= 0)&(x+1 < iw)&(y+1 < ih)
    fx, fy = px-x, py-y
    x, y = np.clip(x, 0, iw-2), np.clip(y, 0, ih-2)
    zs, residuals, weights, colors = [], [], [], []
    for dy in [0, 1]:
        for dx in [0, 1]:
            xx, yy = x+dx, y+dy
            tx, ty = (xx+ix+.5)/rw, (yy+iy+.5)/rh
            z = depth[yy, xx]
            bx, by, _, forward = project(tx, ty, z, m)
            mv = motion[yy, xx].astype('f4')
            residual = np.hypot((mv[..., 0]-(bx-tx))*ow, (mv[..., 1]-(by-ty))*oh)
            valid &= forward&np.isfinite(residual)&np.isfinite(z)
            zs.append(z)
            residuals.append(residual)
            weights.append((fx if dx else 1-fx)*(fy if dy else 1-fy))
            if color is not None:
                colors.append(color[yy, xx, :3])
    return np.array(zs), np.array(residuals), np.array(weights), np.array(colors), valid


class CausalRecovery:
    def __init__(self, region, margin=8, rate_limit=None):
        self.region, self.margin, self.rate_limit = region, margin, rate_limit
        self.previous = None

    def step(self, m, color, depth, raw, output):
        rx, ry, width, height = self.region
        rw, rh = m['renderSize']
        ow, oh = m['outputSize']
        (ix, iy, iw, ih), (ox, oy, _, _) = regions(m)
        jx, jy = m['rasterJitterPixels']
        Y, X = np.mgrid[ry:ry+height, rx:rx+width]
        ux, uy = (X+ox+.5)/ow+jx/rw, (Y+oy+.5)/oh+jy/rh
        x = np.clip(np.floor(ux*rw-ix).astype(int), 0, iw-1)
        y = np.clip(np.floor(uy*rh-iy).astype(int), 0, ih-1)
        center = depth[y, x]
        zs, residual, _, colors, good = taps(ux, uy, m, depth, raw, color)
        zlin = linear(zs, m)
        coherent = good&(zs.max(0) < .99999)&(zlin.max(0) < zlin.min(0)*1.01)
        stationary = residual.max(0) < .05
        eligible = coherent&stationary
        age = np.zeros(X.shape, dtype='u1')
        event = np.zeros(X.shape, dtype=bool)
        previous_offset = np.zeros((*X.shape, 3), dtype='f4')
        if self.previous is not None and not m['reset']:
            p = self.previous
            pm = p['meta']
            if m['renderSize'] != pm['renderSize'] or m['outputSize'] != pm['outputSize'] or regions(m) != regions(pm):
                raise ValueError('Capture layout changed; reset required')
            bx, by, bz, forward = project(ux, uy, center, m)
            oldz, oldresidual, weights, _, supported = taps(bx, by, pm, p['depth'], p['raw'])
            expected = linear(bz, pm)
            closer = linear(oldz, pm) < expected[None]*.98
            independent = oldresidual > .1
            event = eligible&forward&supported&((weights*(closer&independent)).sum(0) >= .25)
            # Age is stored on the unjittered output grid, unlike input depth.
            px = np.floor((bx-pm['rasterJitterPixels'][0]/rw)*ow-ox-rx).astype(int)
            py = np.floor((by-pm['rasterJitterPixels'][1]/rh)*oh-oy-ry).astype(int)
            inside = (px >= 0)&(py >= 0)&(px < width)&(py < height)
            px, py = np.clip(px, 0, width-1), np.clip(py, 0, height-1)
            old_age = p['age'][py, px]
            same_depth = np.abs(linear(p['center'][py, px], pm)-expected) < expected*.01
            carry = eligible&forward&inside&same_depth&(old_age > 0)&(old_age < 16)
            age[carry] = old_age[carry]+1
            if self.rate_limit is not None:
                qx = (bx-pm['rasterJitterPixels'][0]/rw)*ow-ox-rx-.5
                qy = (by-pm['rasterJitterPixels'][1]/rh)*oh-oy-ry-.5
                transported = np.stack([sample(p['offset'][..., c], qx, qy) for c in range(3)], -1)
                previous_offset = np.where(carry[..., None], transported, 0)
            # A continuing event must not repeatedly refresh an existing age.
            age[event&(age == 0)] = 1
        weight = np.where(age > 0, np.minimum((17-age.astype('f4'))/8, 1), 0)
        patch = np.asarray(output[ry:ry+height, rx:rx+width, :3], dtype='f4')
        bounded = np.clip(patch, colors.min(0).astype('f4')-self.margin,
                          colors.max(0).astype('f4')+self.margin)
        offset = (bounded-patch)*weight[..., None]
        if self.rate_limit is not None:
            offset = np.where((age > 0)[..., None],
                np.clip(offset, previous_offset-self.rate_limit, previous_offset+self.rate_limit), 0)
        result = np.clip(patch+offset, 0, 255)
        self.previous = dict(meta=m, depth=depth, raw=raw, age=age, center=center, offset=offset)
        return result, dict(age=age, event=event, eligible=eligible,
            changed=np.max(np.abs(result-patch), -1) >= .5)


def run(source, destination, region, margin, max_frames=None, rate_limit=None):
    validation = validate(source, allow_roi=True)
    frames = sorted(source.glob('frame-*'))
    if max_frames is not None:
        frames = frames[:max_frames]
    destination.mkdir(parents=True, exist_ok=True)
    rows = []
    for eye in [0, 1]:
        probe = CausalRecovery(region, margin, rate_limit)
        for f, folder in enumerate(frames):
            m = json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
            if m['depthInverted'] or m['legacyDlssInputs']:
                raise ValueError('Probe requires reviewed standard native inputs')
            _, (_, _, cw, ch) = regions(m)
            rx, ry, width, height = region
            if rx < 0 or ry < 0 or rx+width > cw or ry+height > ch:
                raise ValueError('Correction region outside captured output')
            data = [load(folder/f'eye-{eye}-{kind}.afwtex') for kind in ['color', 'depth', 'raw_motion', 'output']]
            result, masks = probe.step(m, data[0], data[1][:, :, 0], data[2], data[3])
            rgba = np.full((*result.shape[:2], 4), 255, dtype='u1')
            rgba[..., :3] = np.rint(np.clip(result, 0, 255)).astype('u1')
            save(destination/f'frame-{f:03}-eye-{eye}.afwtex', rgba, 28)
            np.savez_compressed(destination/f'masks-{f:03}-eye-{eye}.npz', **masks)
            rows.append(dict(frame=f, eye=eye, eligible=int(masks['eligible'].sum()),
                events=int(masks['event'].sum()), active=int((masks['age'] > 0).sum()),
                changed=int(masks['changed'].sum()),
                absoluteChange=float(np.abs(result-data[3][ry:ry+height, rx:rx+width, :3]).sum())))
    report = dict(description=__doc__, source=str(source.resolve()), region=region,
        margin=margin, rateLimit=rate_limit, validation=validation, rows=rows,
        constants=dict(currentDepthTolerance=.01, previousDepthSeparation=.02,
            currentMotionResidualMax=.05, previousMotionResidualMin=.1,
            previousOccluderWeightMin=.25, lifetimeFrames=16, fullStrengthFrames=9))
    (destination/'causal-probe.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(dict(frames=len(frames), eyes=2,
        eventSamples=sum(r['events'] for r in rows), changedSamples=sum(r['changed'] for r in rows)), indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    parser.add_argument('--region', type=int, nargs=4, required=True)
    parser.add_argument('--margin', type=float, default=8)
    parser.add_argument('--max-frames', type=int)
    parser.add_argument('--rate-limit', type=float)
    args = parser.parse_args()
    run(args.source, args.destination, args.region, args.margin, args.max_frames, args.rate_limit)
