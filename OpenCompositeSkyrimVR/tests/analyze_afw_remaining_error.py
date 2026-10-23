"""Inspect V318 residuals at native pixel scale, before player/UI composition.

Read-only with respect to capture/replay inputs. These are frozen same-frame
native-reference comparisons, not a measured temporal sequence. Output masks
are fixed from V316 coverage and player composition, never candidate admission.
"""
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ART = Path(__file__).resolve().parent / 'artifacts'
BASE = ART / 'v318-direct-render-benchmark'
OUT = BASE / 'offline-review'
LUMA = np.array([.2126, .7152, .0722], np.float32)


def box(a, radius):
    if not radius:
        return a
    k = 2 * radius + 1
    p = np.pad(a, ((radius, radius), (radius, radius)), mode='reflect')
    integral = np.pad(p, ((1, 0), (1, 0))).cumsum(0, dtype=np.float64).cumsum(1)
    return (integral[k:, k:] - integral[:-k, k:] - integral[k:, :-k] + integral[:-k, :-k]) / (k * k)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    try:
        font = ImageFont.truetype('C:/Windows/Fonts/arial.ttf', 19)
    except OSError:
        font = ImageFont.load_default()
    reports = []
    for path in sorted((ART / 'v316-direct-render-benchmark/runtime/captures').glob('native-fed-*/capture.json')):
        r = json.loads(path.read_text())
        assert r['complete'] and r['nativeReferenceValid'] and r['nativePartnerIsScoreOnly']
        fs = {f['name']: f for f in r['files']}
        h, w = fs['warped_world']['height'], fs['warped_world']['width']

        def rgba(name):
            f = fs[name]
            assert f['format'] == 28
            return np.memmap(path.parent / f['file'], np.uint8, 'r', shape=(f['height'], f['width'], 4))

        original = rgba('warped_world')
        player = rgba('warped_player_composite')
        native = rgba('native_world_atlas')[:, r['targetEye'] * w:(r['targetEye'] + 1) * w, :3]
        candidate = np.memmap(BASE / 'recorded-appearance' / path.parent.name / 'candidate.bin', np.uint8, 'r', shape=(h, w, 4))
        history = rgba('history_color')
        depth = np.memmap(path.parent / fs['warped_depth']['file'], np.float32, 'r', shape=(h, w))
        target_camera = r['reconstruction']['camera']['cameras'][r['targetEye']]
        history_camera = r['historyCamera']
        matrix = lambda values: np.array(values, np.float64).reshape(4, 4).T
        shift = np.eye(4)
        shift[:3, 3] = np.array(target_camera['origin']) - history_camera['origin']
        target_to_history = matrix(history_camera['vp']) @ shift @ np.linalg.inv(matrix(target_camera['vp']))
        valid = (original[:, :, 3] == 255) & np.all(original[:, :, :3] == player[:, :, :3], axis=2)
        # Keep the original guard excluded for scoring, but do not filter on V318 alpha.
        border = int(np.ceil(min(w, h) * .03))
        valid[:border] = valid[-border:] = False
        valid[:, :border] = valid[:, -border:] = False
        delta = candidate[:, :, :3].astype(np.float32) - native
        lumadelta = delta @ LUMA
        tail = {}
        for threshold in (5, 10, 20):
            tail[str(threshold)] = float((np.abs(lumadelta[valid]) > threshold).mean() * 100)
        by_source = {}
        for name, alpha in [('history_only', 128), ('current_or_mixed', 255), ('uncovered', 0)]:
            m = valid & (candidate[:, :, 3] == alpha)
            if m.any():
                by_source[name] = dict(pixels=int(m.sum()), rgbMAE=float(np.abs(delta[m]).mean()),
                    absLumaP95=float(np.percentile(np.abs(lumadelta[m]), 95)))
        report = dict(frame=r['frame'], physicalTargetEye=r['targetEye'], fixedSupportedPixels=int(valid.sum()),
            percentSupportedPixelsAboveLumaError=tail, bySource=by_source, regions={})
        side = 384
        regions = ([('Water', .50, .40), ('Terrain', .72, .82), ('Trees and shore', .82, .25)]
                   if r['targetEye'] == 0 else
                   [('Water', .25, .40), ('Terrain', .49, .82), ('Trees and shore', .58, .25)])
        sheet = Image.new('RGB', (side * 3, 58 + len(regions) * (side + 42)), '#17191b')
        draw = ImageDraw.Draw(sheet)
        for col, title in enumerate(['Native target', 'V318 reconstructed world', 'Absolute RGB difference x8']):
            draw.text((col * side + 8, 14), title, font=font, fill='white')
        for row, (label, cx, cy) in enumerate(regions):
            x, y = int(cx * w) - side // 2, int(cy * h) - side // 2
            crop = (slice(y, y + side), slice(x, x + side))
            n = np.array(native[crop])
            c = np.array(candidate[crop][:, :, :3])
            m = valid[crop]
            d = c.astype(np.float32) - n
            ld = d @ LUMA
            n_luma = n @ LUMA
            c_luma = c @ LUMA
            scales = {}
            for radius in (0, 1, 4, 16):
                # Require the entire footprint to have fixed supported-world evidence.
                clean = box(m.astype(np.float32), radius) > .999999
                scales[str(radius)] = dict(pixels=int(clean.sum()),
                    absMeanLumaError=float(np.abs(box(ld, radius)[clean]).mean()) if clean.any() else None)
            clean = box(m.astype(np.float32), 4) > .999999
            n_detail = (n_luma - box(n_luma, 4))[clean]
            c_detail = (c_luma - box(c_luma, 4))[clean]
            detail_ratio = float(np.sqrt(np.mean(c_detail ** 2) / np.mean(n_detail ** 2))) if clean.any() else None
            # Compare local contrast in the raw previous native image, before
            # resampling. This is a translated patch statistic, not a pixelwise
            # reference or a proposed reconstruction input lookup.
            center = np.array([(x + side / 2) / w, (y + side / 2) / h])
            clip = target_to_history @ np.array([center[0] * 2 - 1, 1 - center[1] * 2,
                                                depth[y + side // 2, x + side // 2], 1])
            uv = clip[:2] / clip[3] * [.5, -.5] + .5
            hx, hy = np.rint(uv * [w, h] - side / 2).astype(int)
            raw_ratio = None
            if clean.all() and 0 <= hx <= w - side and 0 <= hy <= h - side:
                hl = np.asarray(history[hy:hy + side, hx:hx + side, :3]) @ LUMA
                hd = hl - box(hl, 4)
                raw_ratio = float(np.sqrt(np.mean(hd ** 2) / np.mean(n_detail ** 2)))
            report['regions'][label] = dict(rect=[x, y, side, side], fixedSupportPercent=float(m.mean() * 100),
                rgbMAE=float(np.abs(d[m]).mean()) if m.any() else None,
                signedLuma=float(ld[m].mean()) if m.any() else None,
                lumaErrorByBoxRadius=scales, highFrequencyContrastRatio=detail_ratio,
                rawHistoryApproximateFootprintContrastRatio=raw_ratio,
                historyOnlyPercent=float((candidate[crop][:, :, 3][m] == 128).mean() * 100) if m.any() else None)
            at = 58 + row * (side + 42)
            draw.text((8, at), f'{label} | 1 image pixel = 1 displayed pixel | fixed support {m.mean()*100:.1f}%', font=font, fill='white')
            for col, image in enumerate([n, c, np.uint8(np.minimum(np.abs(d) * 8, 255))]):
                sheet.paste(Image.fromarray(image), (col * side, at + 34))
        sheet.save(OUT / f'{path.parent.name}-detail.png')
        reports.append(report)
    result = dict(captures=reports,
        units='RGB/luminance code values on a 0..255 scale; high-frequency contrast is RMS relative to native',
        scope='Same-frame native target versus frozen V318 replay before player/UI. Fixed masks from captured V316, not candidate-selected.',
        limitations=['No consecutive temporal capture or measured flashing frequency.',
            'View-dependent lighting, animated materials, native temporal filtering and reconstruction resampling can all contribute.',
            'Source alpha describes history-only versus current/mixed world ownership, not proof of each final color lookup.',
            'Raw-history contrast compares an approximately corresponding patch, not registered pixel differences.',
            'Box-filter analysis diagnoses spatial scale; it is not a proposed blur applied to the game.'])
    (OUT / 'remaining-error.json').write_text(json.dumps(result, indent=2, allow_nan=False) + '\n')
    print(json.dumps(result, indent=2, allow_nan=False))


if __name__ == '__main__':
    main()
