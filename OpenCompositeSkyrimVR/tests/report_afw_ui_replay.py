"""Score original/isolated-eye UI against captured RGBA; reference stays on CPU."""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw


def pixels(path, w, h):
    assert path.stat().st_size == w*h*4, path
    return np.memmap(path, mode='r', dtype='u1', shape=(h, w, 4))


def difference(a, b):
    count = int(np.prod(a.shape[:2]))
    bad = changed = peak = total = 0
    for y in range(0, a.shape[0], 128):
        d = np.abs(np.asarray(a[y:y+128], dtype=np.int16)-b[y:y+128])
        peak = max(peak, int(d.max()))
        total += int(d.sum())
        changed += int(np.any(d != 0, axis=2).sum())
        bad += int(np.any(d > 1, axis=2).sum())
    return dict(pixels=count, changedPixels=changed, overOneCodeValue=bad,
                maxCodeError=peak, meanChannelCodeError=total/(count*a.shape[2]))


def report(inputs, hardware, software, output):
    output.mkdir(parents=True, exist_ok=True)
    manifest = json.loads((inputs/'manifest.json').read_text())
    rows, cross_device, software_mono = [], [], []
    for sample in (1, 2):
        name = f'sample-{sample}'
        meta = dict(line.split('=', 1) for line in (inputs/'gpu-inputs'/name/'metadata.txt').read_text().splitlines() if '=' in line)
        w, h, fmt, bpp = map(int, meta['assembled-ui-full_layout'].split(','))
        assert (fmt, bpp) == (28, 4)
        target = pixels(inputs/'cpu-reference'/name/'assembled-ui-full.bin', w, h)
        worlds = [pixels(inputs/'cpu-reference'/name/f'{n}.bin', w, h)
                  for n in ['world-before-ui-full', 'world-after-ui-full']]
        original = pixels(hardware/f'{name}-stereo-poison0.bin', w, h)
        match = difference(original, target)
        assert match['changedPixels'] == 0, 'original producer does not reproduce recorded RGBA'
        sheet = Image.new('RGB', (1440, 2*430), '#171717')
        draw = ImageDraw.Draw(sheet)
        for eye in (0, 1):
            mono = pixels(hardware/f'{name}-eye{eye}-poison0.bin', w//2, h)
            expected = target[:, eye*w//2:(eye+1)*w//2]
            metrics = difference(mono, expected)
            # Independent mono rasterization changes floating-point viewport
            # rounding at a few text edges. Record these, never call bit-exact.
            assert metrics['maxCodeError'] <= 2 and metrics['overOneCodeValue'] < 500
            before, after = [v[:, eye*w//2:(eye+1)*w//2, :3] for v in worlds]
            composited = np.minimum(255., mono[:,:,:3].astype('f4') + before * (mono[:,:,3:4].astype('f4')/255.))
            delta = np.abs(composited-after)
            composite = dict(maxCodeError=float(delta.max()), overTwoCodes=int(np.any(delta > 2, axis=2).sum()))
            assert composite['maxCodeError'] <= 3 and composite['overTwoCodes'] < 500
            images = [after, np.rint(composited).astype('u1'), np.minimum(255, delta*32).astype('u1')]
            for col, (label, image) in enumerate(zip(['native final (CPU reference)', 'independent eye UI + reference world', 'absolute difference x32'], images)):
                thumbnail = Image.fromarray(np.asarray(image)); thumbnail.thumbnail((480,400))
                sheet.paste(thumbnail, (col*480, eye*430+28))
                draw.text((col*480+6,eye*430+6),f'eye {eye}: {label}',fill='white')
            rows.append(dict(sample=sample, eye=eye, originalStereo=match, isolatedEye=metrics,
                             compositeAgainstNative=composite))
        sheet.save(output/f'{name}-menus.png')
        for suffix in ['stereo', 'eye0', 'eye1']:
            cols = w if suffix == 'stereo' else w//2
            for root in [hardware, software]:
                a = pixels(root/f'{name}-{suffix}-poison0.bin', cols, h)
                b = pixels(root/f'{name}-{suffix}-poison1.bin', cols, h)
                assert difference(a,b)['changedPixels'] == 0, 'omitted resources affect output'
            cross = difference(pixels(hardware/f'{name}-{suffix}-poison0.bin', cols, h),
                               pixels(software/f'{name}-{suffix}-poison0.bin', cols, h))
            cross_device.append(dict(sample=sample, mode=suffix, **cross))
            # WARP and this GPU do not produce identical filtered text, even
            # with the original stereo draw. Do not conflate that discrepancy
            # with isolating the eyes. Compare WARP mono to its own stereo.
            if suffix != 'stereo':
                eye = int(suffix[-1])
                stereo_sw = pixels(software/f'{name}-stereo-poison0.bin', w, h)
                isolated_sw = pixels(software/f'{name}-{suffix}-poison0.bin', w//2, h)
                own = difference(isolated_sw, stereo_sw[:,eye*w//2:(eye+1)*w//2])
                assert own['maxCodeError'] <= 2 and own['overOneCodeValue'] < 500
                software_mono.append(dict(sample=sample, eye=eye, **own))
    result = dict(schema=98, rows=rows, originalStereoBitExact=True, isolatedEyeValidatedForCapturedJournal=True,
                  nativeWorldOrDepthGPUInputs=0, poisonInvariant=True, runtimeEligible=False,
                  performanceRepresentative=False, scope=manifest['scope'],
                  softwareIsolatedVsStereo=software_mono, hardwareVsSoftware=cross_device,
                  limitations=['Two Journal poses only, not all UI', 'Far synthetic depth; occluded world UI untested',
                               'Reference world used only by CPU visualization, not a source-only final-world quality proof'])
    (output/'audit.json').write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(result))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ['inputs', 'hardware', 'software', 'output']:
        p.add_argument(name, type=Path)
    a = p.parse_args()
    report(a.inputs, a.hardware, a.software, a.output)
