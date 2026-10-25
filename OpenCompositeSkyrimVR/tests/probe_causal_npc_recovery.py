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
    def __init__(self, region, margin=8, rate_limit=None, mode='bounds', guard_radius=0, persistent_mask=False, soft_depth=False, lifetime=16, protect_foreground=False):
        self.region, self.margin, self.rate_limit = region, margin, rate_limit
        self.mode, self.guard_radius = mode, guard_radius
        self.persistent_mask = persistent_mask
        self.soft_depth, self.lifetime = soft_depth, lifetime
        self.protect_foreground = protect_foreground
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
        zs, residual, current_weights, colors, good = taps(ux, uy, m, depth, raw, color)
        fresh = (colors.astype('f4')*current_weights[..., None]).sum(0).astype('f4')
        repair, count = fresh.copy(), np.ones(X.shape, dtype='f4')
        zlin = linear(zs, m)
        coherent = good&(zs.max(0) < .99999)&(zlin.max(0) < zlin.min(0)*1.01)
        stationary = residual.max(0) < .05
        eligible = coherent&stationary
        color_low, color_high = colors.min(0).astype('f4'), colors.max(0).astype('f4')
        application_strength = np.ones(X.shape, dtype='f4')
        if self.soft_depth:
            tx, ty = (x+ix+.5)/rw, (y+iy+.5)/rh
            cx, cy, _, _ = project(tx, ty, center, m)
            center_residual = np.hypot((raw[y, x, 0]-(cx-tx))*ow, (raw[y, x, 1]-(cy-ty))*oh)
            same_surface = (np.abs(zlin-linear(center, m)) < linear(center, m)*.01)&(residual < .05)
            coverage = (current_weights*same_surface).sum(0)
            fresh = (colors*current_weights[..., None]*same_surface[..., None]).sum(0)/np.maximum(coverage[..., None], 1e-6)
            repair = fresh.copy()
            eligible = good&(center < .99999)&(center_residual < .05)&(coverage >= .5)
            application_strength = np.clip((coverage-.5)/.4, 0, 1)
            color_low = np.where(same_surface[..., None], colors, 255).min(0).astype('f4')
            color_high = np.where(same_surface[..., None], colors, 0).max(0).astype('f4')
        application_guard = eligible.copy()
        if self.protect_foreground:
            mx, my = np.floor(ux*ow).astype(int), np.floor(uy*oh).astype(int)
            inner = np.ones(X.shape, dtype='f4')
            for gy in [-1, 0, 1]:
                for gx in [-1, 0, 1]:
                    tx = ((2*np.clip(mx+gx, 0, ow-1)+1)*rw)//(2*ow)-ix
                    ty = ((2*np.clip(my+gy, 0, oh-1)+1)*rh)//(2*oh)-iy
                    application_guard &= (tx >= 0)&(ty >= 0)&(tx < iw)&(ty < ih)
                    tx, ty = np.clip(tx, 0, iw-1), np.clip(ty, 0, ih-1)
                    inner = np.minimum(inner, depth[ty, tx])
            application_guard &= linear(inner, m) >= linear(center, m)*.99
        if self.guard_radius:
            for gy in range(-self.guard_radius, self.guard_radius+1):
                for gx in range(-self.guard_radius, self.guard_radius+1):
                    tx, ty = x+gx, y+gy
                    inside_guard = (tx >= 0)&(ty >= 0)&(tx < iw)&(ty < ih)
                    tx, ty = np.clip(tx, 0, iw-1), np.clip(ty, 0, ih-1)
                    application_guard &= inside_guard&(np.abs(linear(depth[ty, tx], m)-linear(center, m)) < linear(center, m)*.01)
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
            carry_surface = eligible
            if self.persistent_mask:
                tx, ty = (x+ix+.5)/rw, (y+iy+.5)/rh
                cx, cy, _, _ = project(tx, ty, center, m)
                center_residual = np.hypot((raw[y, x, 0]-(cx-tx))*ow, (raw[y, x, 1]-(cy-ty))*oh)
                carry_surface = (center < .99999)&np.isfinite(center_residual)&(center_residual < .05)
            carry = carry_surface&forward&inside&same_depth&(old_age > 0)&(old_age < self.lifetime)
            age[carry] = old_age[carry]+1
            qx = (bx-pm['rasterJitterPixels'][0]/rw)*ow-ox-rx-.5
            qy = (by-pm['rasterJitterPixels'][1]/rh)*oh-oy-ry-.5
            if self.mode == 'fresh-history':
                x0, y0 = np.floor(qx).astype(int), np.floor(qy).astype(int)
                fx, fy = qx-x0, qy-y0
                total = np.zeros(X.shape, dtype='f4')
                old_color = np.zeros((*X.shape, 3), dtype='f4')
                old_count = np.zeros(X.shape, dtype='f4')
                for gy in [0, 1]:
                    for gx in [0, 1]:
                        tx, ty = x0+gx, y0+gy
                        valid_history = (tx >= 0)&(ty >= 0)&(tx < width)&(ty < height)
                        tx, ty = np.clip(tx, 0, width-1), np.clip(ty, 0, height-1)
                        valid_history &= (p['age'][ty, tx] > 0)&(p['count'][ty, tx] > 0)&(np.abs(linear(p['center'][ty, tx], pm)-expected) < expected*.01)
                        weight = (fx if gx else 1-fx)*(fy if gy else 1-fy)*valid_history
                        total += weight
                        old_color += p['repair'][ty, tx]*weight[..., None]
                        old_count += p['count'][ty, tx]*weight
                valid_history = carry&(total >= .75)
                old_color /= np.maximum(total[..., None], 1e-6)
                old_count /= np.maximum(total, 1e-6)
                old_color = np.clip(old_color, color_low-self.margin, color_high+self.margin)
                n = np.minimum(old_count, 3)
                repair = np.where(valid_history[..., None], (old_color*n[..., None]+fresh)/(n[..., None]+1), fresh)
                count = np.where(valid_history, n+1, 1)
                if self.persistent_mask:
                    repair = np.where(eligible[..., None], repair, old_color)
                    count = np.where(eligible, count, np.where(valid_history, old_count, 0))
            if self.rate_limit is not None:
                transported = np.stack([sample(p['offset'][..., c], qx, qy) for c in range(3)], -1)
                previous_offset = np.where(carry[..., None], transported, 0)
            # A continuing event must not repeatedly refresh an existing age.
            age[event&(age == 0)] = 1
        weight = np.where((age > 0)&application_guard, np.minimum((self.lifetime+1-age.astype('f4'))/max(1,self.lifetime//2), 1), 0)*application_strength
        patch = np.asarray(output[ry:ry+height, rx:rx+width, :3], dtype='f4')
        bounded = np.clip(patch, color_low-self.margin, color_high+self.margin)
        if self.mode == 'current':
            bounded = fresh
        elif self.mode == 'fresh-history':
            bounded = repair
        offset = (bounded-patch)*weight[..., None]
        if self.rate_limit is not None:
            # Never carry a smoothed correction through current foreground.
            offset = np.where(((age > 0)&application_guard)[..., None],
                np.clip(offset, previous_offset-self.rate_limit, previous_offset+self.rate_limit), 0)
        result = np.clip(patch+offset, 0, 255)
        self.previous = dict(meta=m, depth=depth, raw=raw, age=age, center=center, offset=offset, repair=repair, count=count)
        return result, dict(age=age, event=event, eligible=eligible,
            strength=weight, changed=np.max(np.abs(result-patch), -1) >= .5)


def run(source, destination, region, margin, max_frames=None, rate_limit=None, mode='bounds', guard_radius=0, persistent_mask=False, soft_depth=False, lifetime=16, protect_foreground=False):
    validation = validate(source, allow_roi=True)
    frames = sorted(source.glob('frame-*'))
    if max_frames is not None:
        frames = frames[:max_frames]
    destination.mkdir(parents=True, exist_ok=True)
    rows = []
    for eye in [0, 1]:
        probe = CausalRecovery(region, margin, rate_limit, mode, guard_radius, persistent_mask, soft_depth, lifetime, protect_foreground)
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
        margin=margin, rateLimit=rate_limit, mode=mode, guardRadius=guard_radius, persistentMask=persistent_mask, softDepth=soft_depth, protectForeground=protect_foreground, validation=validation, rows=rows,
        constants=dict(currentDepthTolerance=.01, previousDepthSeparation=.02,
            currentMotionResidualMax=.05, previousMotionResidualMin=.1,
            previousOccluderWeightMin=.25, lifetimeFrames=lifetime, fullStrengthFrames=lifetime+1-max(1,lifetime//2)))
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
    parser.add_argument('--mode', choices=['bounds', 'current', 'fresh-history'], default='bounds')
    parser.add_argument('--guard-radius', type=int, choices=[0, 1, 2], default=0)
    parser.add_argument('--persistent-mask', action='store_true')
    parser.add_argument('--soft-depth', action='store_true')
    parser.add_argument('--lifetime', type=int, choices=[4, 8, 16], default=16)
    parser.add_argument('--protect-foreground', action='store_true')
    args = parser.parse_args()
    run(args.source, args.destination, args.region, args.margin, args.max_frames, args.rate_limit, args.mode, args.guard_radius, args.persistent_mask, args.soft_depth, args.lifetime, args.protect_foreground)
