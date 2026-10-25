"""Camera-stabilized background recovery in reviewed 64-frame NPC captures.

Late clear DLSS output is a comparison reference, not high-resolution truth.
Depth visibility is conservative: all four input taps must agree. Mixed edge
samples are excluded. This measures output changes after confirmed occlusion;
it does not expose DLSS's private history or prove the cause of every blur.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load
from check_temporal_image_alignment import sample
from validate_native_temporal_capture import validate


def run(root, destination):
    reviewed_regions = {
        'NativeROI-20261025-075905-438803062': (650, 850, 250, 160),
        'NativeROI-20261025-082530-440388937': (750, 870, 140, 110),
    }
    if root.name not in reviewed_regions:
        raise ValueError('Review scene/reference ROI before reuse')
    rx, ry, width, height = reviewed_regions[root.name]
    validation = validate(root, allow_roi=True)
    destination.mkdir(parents=True, exist_ok=True)
    summaries = []
    for eye in [0, 1]:
        meta = [json.loads((root/f'frame-{f:03}'/f'eye-{eye}.json').read_text())['dispatch'] for f in range(64)]
        ref = meta[-1]
        rw, rh = ref['renderSize']
        ow, oh = ref['outputSize']
        ix, iy, iw, ih = ref['captureRegions']['input']
        ox, oy, _, _ = ref['captureRegions']['output']
        # Both captured eye crops were centered on the same headset direction.
        Y, X = np.mgrid[ry:ry+height, rx:rx+width]
        uvx = (X+ox+.5)/ow+ref['rasterJitterPixels'][0]/rw
        uvy = (Y+oy+.5)/oh+ref['rasterJitterPixels'][1]/rh
        depth = load(root/f'frame-063/eye-{eye}-depth.afwtex')[:, :, 0]
        sx, sy = np.floor(uvx*rw-ix).astype(int), np.floor(uvy*rh-iy).astype(int)
        zref = depth[sy, sx]
        vector = np.stack([uvx*2-1, 1-uvy*2, zref, np.ones_like(zref)]).reshape(4, -1)
        invref = np.linalg.inv(np.array(ref['currentVP']).reshape(4, 4).T)
        bg, occluded, inputs, outputs, sdk_errors, native_errors = [], [], [], [], [], []
        color_low, color_high = [], []
        previous_uv = None
        donor_ratios, resolve_errors = [], []
        for f, m in enumerate(meta):
            shift = np.eye(4)
            shift[:3, 3] = np.array(ref['currentOrigin'])-m['currentOrigin']
            clip = (np.array(m['currentVP']).reshape(4, 4).T@shift@invref@vector).reshape(4, *X.shape)
            uv = np.stack([clip[0]/clip[3]*.5+.5, .5-clip[1]/clip[3]*.5])
            px, py = uv[0]*rw-.5-ix, uv[1]*rh-.5-iy
            good = (px >= 1)&(py >= 1)&(px < iw-2)&(py < ih-2)&(clip[3] > 0)&(zref < .99999)
            x0, y0 = np.clip(np.floor(px).astype(int), 0, iw-2), np.clip(np.floor(py).astype(int), 0, ih-2)
            current = load(root/f'frame-{f:03}/eye-{eye}-depth.afwtex')[:, :, 0]
            near, far = m['nearZ'], m['farZ']
            linear = lambda z: near*far/(far-np.asarray(z, dtype='f8')*(far-near))
            expected = linear(clip[2]/clip[3])
            visible = good.copy()
            hidden = good.copy()
            for dy in [0, 1]:
                for dx in [0, 1]:
                    actual = linear(current[y0+dy, x0+dx])
                    visible &= np.abs(actual-expected) < expected*.01
                    hidden &= actual < expected*.98
            color = load(root/f'frame-{f:03}/eye-{eye}-color.afwtex')
            taps = np.stack([color[y0+dy, x0+dx, :3] for dy in [0, 1] for dx in [0, 1]])
            color_low.append(taps.min(0))
            color_high.append(taps.max(0))
            output = load(root/f'frame-{f:03}/eye-{eye}-output.afwtex')
            qx = (uv[0]-m['rasterJitterPixels'][0]/rw)*ow-.5-ox
            qy = (uv[1]-m['rasterJitterPixels'][1]/rh)*oh-.5-oy
            inputs.append(np.stack([sample(color[:, :, c], px, py) for c in range(3)], -1).astype('f4'))
            outputs.append(np.stack([sample(output[:, :, c], qx, qy) for c in range(3)], -1).astype('f4'))
            if f:
                delta = (np.array(meta[f-1]['rasterJitterPixels'])-m['rasterJitterPixels'])/[rw, rh]
                expected_uv = np.moveaxis(previous_uv-uv, 0, -1)-delta
                native = load(root/f'frame-{f:03}/eye-{eye}-raw_motion.afwtex')
                nnx = np.clip(np.floor(px+.5).astype(int), 0, iw-1)
                nny = np.clip(np.floor(py+.5).astype(int), 0, ih-1)
                native_uv = native[nny, nnx].astype('f4')-delta
                motion = load(root/f'frame-{f:03}/eye-{eye}-motion.afwtex')
                # SDK motion lives on the jittered raster grid, unlike output
                # color. Do not subtract raster jitter when locating its texel.
                mx = np.clip(np.floor(uv[0]*ow-ox).astype(int), 0, motion.shape[1]-1)
                my = np.clip(np.floor(uv[1]*oh-oy).astype(int), 0, motion.shape[0]-1)
                sdk_errors.append(np.linalg.norm((motion[my, mx]-expected_uv)*[ow, oh], axis=-1))
                native_errors.append(np.linalg.norm((native_uv-expected_uv)*[ow, oh], axis=-1))
                donor_depth = np.ones(X.shape, dtype='f4')
                donor_x, donor_y = nnx.copy(), nny.copy()
                for dy in [-1, 0, 1]:
                    for dx in [-1, 0, 1]:
                        tx = np.clip(((2*(mx+ox+dx)+1)*rw)//(2*ow)-ix, 0, iw-1)
                        ty = np.clip(((2*(my+oy+dy)+1)*rh)//(2*oh)-iy, 0, ih-1)
                        z = current[ty, tx]
                        use = z < donor_depth
                        donor_depth[use], donor_x[use], donor_y[use] = z[use], tx[use], ty[use]
                donor_ratios.append(linear(donor_depth)/expected)
                reproduced = (native[donor_y, donor_x].astype('f4')-delta).astype('f2')
                resolve_errors.append(np.linalg.norm((motion[my, mx]-reproduced)*[ow, oh], axis=-1))
            else:
                sdk_errors.append(np.full(X.shape, np.nan))
                native_errors.append(np.full(X.shape, np.nan))
                donor_ratios.append(np.full(X.shape, np.nan))
                resolve_errors.append(np.full(X.shape, np.nan))
            previous_uv = uv
            bg.append(visible)
            occluded.append(hidden)
        bg, occluded = np.array(bg), np.array(occluded)
        inputs, outputs = np.array(inputs), np.array(outputs)
        late_clear = bg[-8:].all(0)
        covered = late_clear&(occluded.sum(0) >= 2)
        control = late_clear&bg.all(0)
        late = np.median(outputs[-8:], axis=0)
        late_variation = np.abs(outputs[-8:]-late).mean((0, 3))
        # A fluctuating late reference cannot establish a clean recovery value.
        covered &= late_variation < 3
        control &= late_variation < 3
        last_hidden = np.where(occluded, np.arange(64)[:, None, None], -1).max(0)
        first_clear = np.full(X.shape, 64, dtype=int)
        for f in range(64):
            first_clear = np.where((f > last_hidden)&bg[f]&(first_clear == 64), f, first_clear)
        error = np.abs(outputs-late).mean(-1)
        input_error = np.abs(inputs-late).mean(-1)
        sdk_errors, native_errors = np.array(sdk_errors), np.array(native_errors)
        donor_ratios, resolve_errors = np.array(donor_ratios), np.array(resolve_errors)
        yy, xx = np.mgrid[:X.shape[0], :X.shape[1]]
        actor = outputs[np.maximum(last_hidden, 0), yy, xx]
        actor_direction = actor-late
        contrast = np.linalg.norm(actor_direction, axis=-1)
        color_residue = ((outputs-late)*actor_direction).sum(-1)/np.maximum(contrast**2, 1)
        late_input = np.median(inputs[-8:], axis=0)
        actor_input = inputs[np.maximum(last_hidden, 0), yy, xx]
        input_direction = actor_input-late_input
        input_contrast = np.linalg.norm(input_direction, axis=-1)
        input_residue = ((inputs-late_input)*input_direction).sum(-1)/np.maximum(input_contrast**2, 1)
        rows = []
        for lo, hi in [(1, 2), (3, 4), (5, 8), (9, 16), (17, 32)]:
            ages = np.arange(64)[:, None, None]-first_clear[None]+1
            mask = covered[None]&bg&(ages >= lo)&(ages <= hi)
            values = error[mask]
            color_mask = mask&(contrast[None] > 20)&(input_contrast[None] > 20)
            wrong_motion = mask&(sdk_errors > .05)
            matched_control = []
            for f in range(64):
                if mask[f].any():
                    matched_control.extend(error[f][control].tolist())
            rows.append(dict(ageFrames=[lo, hi], pixelFrameSamples=int(mask.sum()),
                points=int(mask.any(0).sum()), meanLateOutputDifference=float(values.mean()) if values.size else None,
                medianLateOutputDifference=float(np.median(values)) if values.size else None,
                meanInputDifference=float(input_error[mask].mean()) if values.size else None,
                meanNeverOccludedDifference=float(np.mean(matched_control)) if matched_control else None,
                sdkMotionErrorP50P95Max=np.nanpercentile(sdk_errors[mask], [50, 95, 100]).tolist() if values.size else [],
                nativeMotionErrorP50P95Max=np.nanpercentile(native_errors[mask], [50, 95, 100]).tolist() if values.size else [],
                fractionMotionErrorAbove005=float(wrong_motion.sum()/mask.sum()) if mask.any() else None,
                closerDonorFractionWhenMotionDiffers=float(np.mean(donor_ratios[wrong_motion] < .98)) if wrong_motion.any() else None,
                motionResolveReproductionMax=float(np.nanmax(resolve_errors[mask])) if mask.any() else None,
                colorResidueSamples=int(color_mask.sum()),
                outputActorColorProjection=float(np.mean(color_residue[color_mask])) if color_mask.any() else None,
                inputActorColorProjection=float(np.mean(input_residue[color_mask])) if color_mask.any() else None))
        cohorts = []
        early = covered[None]&bg&(ages >= 1)&(ages <= 2)
        for label, subset in [('accurate_sdk', sdk_errors < .01), ('borrowed_sdk', sdk_errors > .05)]:
            mask = early&subset
            color_mask = mask&(contrast[None] > 20)&(input_contrast[None] > 20)
            cohorts.append(dict(cohort=label, samples=int(mask.sum()),
                meanLateOutputDifference=float(error[mask].mean()) if mask.any() else None,
                meanActorColorProjection=float(color_residue[color_mask].mean()) if color_mask.any() else None))
        summary = dict(eye=eye, clearReferencePoints=int(late_clear.sum()),
            previouslyOccludedPoints=int(covered.sum()), neverOccludedControlPoints=int(control.sum()),
            referenceRegion=[rx, ry, width, height], rows=rows, earlyMotionCohorts=cohorts)
        summaries.append(summary)
        np.savez_compressed(destination/f'background-traces-eye{eye}.npz', input=inputs, output=outputs,
            background=bg, occluded=occluded, candidates=covered, controls=control, firstClear=first_clear,
            lateReference=late, error=error, sdkMotionError=sdk_errors, nativeMotionError=native_errors,
            actorColorProjection=color_residue, inputActorColorProjection=input_residue,
            actorContrast=contrast, inputActorContrast=input_contrast,
            currentColorLow=np.array(color_low), currentColorHigh=np.array(color_high))
        scene = load(root/f'frame-063/eye-{eye}-output.afwtex')[ry:ry+height, rx:rx+width, :3]
        marked = np.asarray(scene).copy()
        marked[covered] = [255, 30, 30]
        sheet = Image.new('RGB', (1500, 520), (25, 25, 25))
        draw = ImageDraw.Draw(sheet)
        for col, (label, pixels) in enumerate([('Late frame (reference coordinates)', scene),
                ('Red: previously occluded, now clear', marked), ('Late-clear comparison reference', late)]):
            sheet.paste(Image.fromarray(np.uint8(np.clip(pixels, 0, 255))).resize((500, 320), Image.Resampling.NEAREST), (col*500, 30))
            draw.text((col*500+5, 8), label, fill='white')
        for i, row in enumerate(rows):
            draw.text((10, 365+i*25),
                f"Clear age {row['ageFrames']}: samples={row['pixelFrameSamples']}; "
                f"late-output difference={row['meanLateOutputDifference']:.3f}; "
                f"control={row['meanNeverOccludedDifference']:.3f}; "
                f"SDK motion p95={row['sdkMotionErrorP50P95Max'][1]:.4f} output px",
                fill='white')
        sheet.save(destination/f'background-recovery-eye{eye}.png')
    result = dict(description=__doc__, capture=root.name, validation=validation, summaries=summaries,
        frameTimeMs=[m['deltaTimeMs'] for m in meta],
        limitations='Depth thresholds and late-reference selection can omit the thinnest edges. Pixel samples are correlated; reference may retain residual history. Input differs in spatial sampling and is not directly a quality oracle.')
    (destination/'background-recovery.json').write_text(json.dumps(result, indent=2))
    print(json.dumps(summaries, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    run(args.source, args.destination)
