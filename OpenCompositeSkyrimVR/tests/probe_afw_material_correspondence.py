"""Source-only material correspondence probe; native target is scoring only.

This is an offline hypothesis test, not a runtime algorithm or acceptance test.
Transport both producer maps to the target camera using captured geometry, then
estimate residual material motion from their RG channels. Never fit to native
target color or feed native target pixels into reconstruction.
"""
import json
import argparse
import numpy as np
from PIL import Image
from analyze_afw_remaining_error import ART, LUMA, box
from probe_afw_history_filters import between, project, score

OUT = ART / 'v320-offline-quality/material-correspondence'


def sample(a, uv):
    h, w = a.shape[:2]
    pixel = uv * [w, h] - .5
    base = np.floor(pixel).astype(int)
    f = pixel - base
    out = np.zeros((*uv.shape[:-1], *a.shape[2:]), np.float64)
    for y in (0, 1):
        for x in (0, 1):
            q = np.clip(base + [x, y], 0, [w - 1, h - 1])
            wt = (f[..., 0] if x else 1 - f[..., 0]) * (f[..., 1] if y else 1 - f[..., 1])
            if a.ndim == 3:
                wt = wt[..., None]
            out += a[q[..., 1], q[..., 0]] * wt
    return out


def load(folder):
    record = json.loads((folder / 'capture.json').read_text())
    fs = {f['name']: f for f in record['files']}
    def plane(name):
        f = fs[name]
        dtype, n = {28: (np.uint8, 4), 41: (np.float32, 1), 44: (np.uint32, 1), 62: (np.uint8, 1)}[f['format']]
        a = np.memmap(folder / f['file'], dtype, 'r', shape=(f['height'], f['width'], n))
        if f['format'] == 44:
            return (a[:, :, 0] & 0xffffff).astype(np.float32) / 0xffffff
        return a if n > 1 else a[:, :, 0]
    return record, plane


def mapped(uv, z, target, source, depth):
    m = between(target, source)
    inverse = np.linalg.inv(m)
    at, expected = project(uv, z, m)
    for _ in range(2):
        q = np.clip((at * depth.shape[::-1]).astype(int), 0, np.array(depth.shape[::-1]) - 1)
        _, raw = project(at, depth[q[..., 1], q[..., 0]], inverse)
        at, expected = project(uv, raw, m)
    return at, expected


def main(signal='producer'):
    global OUT
    OUT = OUT / signal
    OUT.mkdir(parents=True, exist_ok=True)
    regions = json.loads((ART / 'v318-direct-render-benchmark/offline-review/remaining-error.json').read_text())['captures']
    reports = []
    for rec in regions:
        folder = next((ART / 'v316-direct-render-benchmark/runtime/captures').glob(f'native-fed-{rec["frame"]}-*'))
        r, plane = load(folder)
        depth = plane('warped_depth')
        h, w = depth.shape
        target = r['reconstruction']['camera']['cameras'][r['targetEye']]
        real = r['reconstruction']['camera']['cameras'][r['realEye']]
        old = r['historyCamera']
        source_depth, history_depth = plane('source_depth'), plane('history_depth')
        current_mask, history_mask = plane('source_water'), plane('history_water')
        old_color = plane('history_color')[:, :, :3]
        baseline = np.memmap(ART / 'v318-direct-render-benchmark/recorded-appearance' / folder.name / 'candidate.bin', np.uint8, 'r', shape=(h, w, 4))
        native = plane('native_world_atlas')[:, r['targetEye'] * w:(r['targetEye'] + 1) * w, :3]
        real_color = plane('native_world_atlas')[:, r['realEye'] * w:(r['realEye'] + 1) * w, :3]
        # Include the fixed water ROI and a second independently selected water
        # region from the largest low-frequency residual, with no parameter fit.
        rects = [rec['regions']['Water']['rect'],
                 ([2048, 1536, 256, 256] if r['targetEye'] == 0 else [1152, 1664, 256, 256])]
        for ri, (x, y, cw, ch) in enumerate(rects):
            yy, xx = np.mgrid[y:y + ch, x:x + cw]
            uv = np.stack([(xx + .5) / w, (yy + .5) / h], -1)
            z = depth[y:y + ch, x:x + cw]
            current_uv, _ = mapped(uv, z, target, real, source_depth)
            history_uv, expected = mapped(uv, z, target, old, history_depth)
            now = sample(current_mask, current_uv)
            was = sample(history_mask, history_uv)
            original = sample(old_color, history_uv)
            match_now = now[:, :, :2] if signal == 'producer' else sample(real_color, current_uv)
            n = native[y:y + ch, x:x + cw].astype(float)
            b = baseline[y:y + ch, x:x + cw, :3].astype(float)
            # Solid water plus consistent depths. RGB of the native target is
            # deliberately not used in any confidence or correspondence choice.
            safe = (now[:, :, 2] > 1) & (was[:, :, 2] > 1)
            safe &= np.abs(sample(history_depth, history_uv) - expected) < 2.3841858e-7 + .005 * np.maximum(1 - expected, 0)
            radius = 8
            margin = 5
            valid = box(safe.astype(float), radius + margin) > .99999
            scores = []
            # A bounded search over already projected producer signals. Each
            # score averages a local patch, not target-reference color.
            best = np.full((ch, cw), np.inf)
            flow = np.zeros((ch, cw, 2))
            zero = None
            for dy in np.arange(-2, 2.1, .5):
                for dx in np.arange(-4, 4.1, .5):
                    q = history_uv + [dx / w, dy / h]
                    other = sample(history_mask, q)[:, :, :2] if signal == 'producer' else sample(old_color, q)
                    delta = other - match_now
                    # Remove a local DC offset, allowing the two eyes' angular
                    # encoding to differ without moving geometry to fit it.
                    err = sum(box(delta[:, :, c] ** 2, radius) - box(delta[:, :, c], radius) ** 2 for c in range(delta.shape[2]))
                    if dx == 0 and dy == 0:
                        zero = err
                    improve = err < best
                    best[improve] = err[improve]
                    flow[improve] = [dx, dy]
            admit = valid & (best < zero * .8)
            corrected = sample(old_color, history_uv + flow / [w, h])
            final = np.where(admit[:, :, None], corrected, b)
            record = dict(capture=folder.name, region=ri, rect=[x, y, cw, ch],
                          validPercent=float(valid.mean() * 100), admittedPercent=float(admit.mean() * 100),
                          medianFlow=np.median(flow[admit], 0).tolist() if admit.any() else None,
                          scores={k: score(a, n, valid) for k, a in [('baseline', b), ('material', final)]})
            reports.append(record)
            sheet = np.concatenate([n, b, final, np.minimum(np.abs(final - n) * 8, 255)], 1)
            Image.fromarray(sheet.astype(np.uint8)).save(OUT / f'{folder.name}-{ri}.png')
            print(json.dumps(record), flush=True)
    (OUT / 'report.json').write_text(json.dumps(dict(nativeTargetInputs=0, runtimeReady=False, regions=reports), indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--signal', choices=['producer', 'color'], default='producer')
    main(parser.parse_args().signal)
