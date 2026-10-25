"""Analytic controls and lifecycle checks for the offline causal experiment.

Uses existing generated full-frame NPC inputs and real K outputs. No SDK runs
are faked here: the experiment is a postprocess of those archived evaluations.
"""
import argparse
import json
from pathlib import Path
import numpy as np
import probe_npc_motion_footprint as scene
from probe_causal_npc_recovery import CausalRecovery
from prepare_temporal_motion_probe import load


def meta(frame):
    phase = int(8*(scene.OW/scene.W)**2+.5)
    def jitter(f):
        return np.array([scene.halton(f%phase+1, 2), scene.halton(f%phase+1, 3)])
    def projection(f):
        j = jitter(f)
        p = np.eye(4)
        p[0, 3], p[1, 3] = 2*j[0]/scene.W, -2*j[1]/scene.H
        return p.T.ravel().tolist()
    m = dict(renderSize=[scene.W, scene.H], outputSize=[scene.OW, scene.OH],
        nearZ=13, farZ=350000, currentOrigin=[0, 0, 0], previousOrigin=[0, 0, 0],
        currentVP=projection(frame), previousVP=projection(frame-1),
        rasterJitterPixels=jitter(frame).tolist(), reset=frame == 0)
    return m, (jitter(frame-1)-jitter(frame))/[scene.W, scene.H]


def score_changed_foreground(root, destination):
    rows = []
    for f in range(24, scene.N):
        original = load(root/f'highmv/k-nearest1-crop-frame{f}-eye0.afwtex')[..., 0].astype('f4')
        candidate = load(destination/f'k-causal-crop-frame{f}-eye0.afwtex')[..., 0].astype('f4')
        y, x = np.nonzero(original != candidate)
        foreground = np.zeros(x.shape, dtype=bool)
        for sy in range(4):
            for sx in range(4):
                foreground |= scene.scene(x+(sx+.5)/4, y+(sy+.5)/4, f)[3] != 0
        x, y = x[foreground], y[foreground]
        truth = load(root/f'frame-{f:03}/truth.afwtex')[..., 0]
        before, after = np.abs(original[y, x]-truth[y, x]), np.abs(candidate[y, x]-truth[y, x])
        rows.append(dict(frame=f, samples=int(x.size), originalErrorSum=float(before.sum()),
            candidateErrorSum=float(after.sum()), worsened=int((after > before).sum())))
    count = sum(r['samples'] for r in rows)
    result = dict(description='Frames 24-47, modified pixels with nonzero 4x4 analytic foreground coverage; not a whole-image metric',
        samples=count, originalMAE=sum(r['originalErrorSum'] for r in rows)/count if count else None,
        candidateMAE=sum(r['candidateErrorSum'] for r in rows)/count if count else None,
        worsened=sum(r['worsened'] for r in rows), rows=rows)
    (destination/'changed-foreground-error.json').write_text(json.dumps(result, indent=2))
    print(json.dumps({k: v for k, v in result.items() if k != 'rows'}, indent=2))


def run(root, destination, margin, mode='bounds', persistent_mask=False, soft_depth=False, lifetime=16, protect_foreground=False):
    destination.mkdir(parents=True, exist_ok=True)
    region = [0, 0, scene.OW, scene.OH]
    summaries = []
    Y, X = np.mgrid[:scene.OH, :scene.OW]
    for static in [False, True]:
        options = dict(mode=mode, persistent_mask=persistent_mask, soft_depth=soft_depth, lifetime=lifetime, protect_foreground=protect_foreground)
        probe = CausalRecovery(region, margin, **options)
        ever = np.zeros(X.shape, dtype=bool)
        changes_foreground, changes_never_covered, changed_total, events = 0, 0, 0, 0
        for f in range(scene.N):
            m, delta = meta(f)
            folder = root/f'frame-{f:03}'
            if static:
                color = load(root/f'static/color-{f}.afwtex')
                depth = load(root/f'static/depth-{f}.afwtex')[:, :, 0]
                native = np.zeros((*depth.shape, 2), dtype='f4')
                output = load(root/f'k-static-crop-frame{f}-eye0.afwtex')
            else:
                color = load(folder/'color.afwtex')
                depth = load(folder/'depth.afwtex')[:, :, 0]
                native = load(folder/'native.afwtex').astype('f4')
                output = load(root/f'highmv/k-nearest1-crop-frame{f}-eye0.afwtex')
            raw = (native+delta).astype('f2')
            result, masks = probe.step(m, color, depth, raw, output)
            rgba = np.full((*result.shape[:2], 4), 255, dtype='u1')
            rgba[..., :3] = np.rint(np.clip(result, 0, 255)).astype('u1')
            if not static:
                scene.save(destination/f'k-causal-crop-frame{f}-eye0.afwtex', rgba, 28)
            changed = np.any(rgba[..., :3] != output[..., :3], -1)
            foreground = np.zeros(X.shape, dtype=bool)
            geometry_frame = scene.N-1 if static else f
            possible = np.zeros(X.shape, dtype=bool)
            for i, scale in enumerate([1, 2, 3]):
                center = 130+190*i+geometry_frame*.35*scale
                possible |= (np.abs(X-center) < 8*scale+1)&(np.abs(Y-190) < 19*scale+1)
            yy, xx = np.nonzero(possible)
            coverage = np.zeros(xx.shape, dtype=bool)
            for sy in range(4):
                for sx in range(4):
                    coverage |= scene.scene(xx+(sx+.5)/4, yy+(sy+.5)/4, geometry_frame)[3] != 0
            foreground[yy, xx] = coverage
            ever |= foreground
            changes_foreground += int((changed&foreground).sum())
            changes_never_covered += int((changed&~ever).sum())
            changed_total += int(changed.sum())
            events += int(masks['event'].sum())
            if f == 25 and not static:
                # Reset kills prior history and suppresses correction, even if
                # that frame otherwise contains a valid disocclusion event.
                reset_probe = CausalRecovery(region, margin, **options)
                reset_probe.previous = probe.previous
                reset_result, reset_masks = reset_probe.step(dict(m, reset=True), color, depth, raw, output)
                assert not reset_masks['age'].any() and not reset_masks['event'].any()
                assert np.array_equal(reset_result, output[..., :3])
        summaries.append(dict(static=static, margin=margin, options=options, events=events,
            changedPixelFrames=changed_total, changedCurrentForeground=changes_foreground,
            changedNeverCoveredBackground=changes_never_covered))
        if static:
            assert events == 0 and changed_total == 0, 'Static control was modified'
    (destination/'analytic-controls.json').write_text(json.dumps(summaries, indent=2))
    print(json.dumps(summaries, indent=2))
    score_changed_foreground(root, destination)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    p.add_argument('--margin', type=float, default=8)
    p.add_argument('--mode', choices=['bounds', 'current', 'fresh-history'], default='bounds')
    p.add_argument('--persistent-mask', action='store_true')
    p.add_argument('--soft-depth', action='store_true')
    p.add_argument('--lifetime', type=int, choices=[4, 8, 16], default=16)
    p.add_argument('--protect-foreground', action='store_true')
    a = p.parse_args()
    run(a.source, a.destination, a.margin, a.mode, a.persistent_mask, a.soft_depth, a.lifetime, a.protect_foreground)
