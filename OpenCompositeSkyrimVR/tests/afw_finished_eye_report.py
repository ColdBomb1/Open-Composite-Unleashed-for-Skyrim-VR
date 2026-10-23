"""Score source-only reconstruction. Target textures are CPU scoring inputs only."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import numpy as np


def texture(path, fmt, dtype, channels=1):
    data = path.read_bytes()
    magic, version, offset, w, h, actual, bpp, pitch = struct.unpack_from('<8s7I', data)
    assert magic[:7] == b'AFWTEX1' and version == 1 and actual == fmt
    assert offset >= 36 and pitch == w*bpp and bpp == np.dtype(dtype).itemsize*channels
    assert len(data) == offset + pitch*h
    shape = (h, w, channels) if channels > 1 else (h, w)
    return np.frombuffer(data, dtype=dtype, offset=offset).reshape(shape)


def report(capture, replay):
    rows = []
    cases = (capture/'cases.txt').read_text().splitlines() if (capture/'cases.txt').exists() else [f'sample-{n}-eye-{n%2}' for n in range(4)]
    for name in cases:
        source, result = capture/name, replay/name
        color = texture(result/'finished-color.afw', 28, 'u1', 4)
        depth = texture(result/'finished-depth.afw', 41, '<f4')
        native = texture(source/'target-depth.afw', 41, '<f4')
        hands = texture(source/'target-mask.afw', 62, 'u1') != 0
        hand_color = texture(source/'target-color.afw', 28, 'u1', 4)
        current = texture(result/'current-color.afw', 28, 'u1', 4)
        history = texture(result/'history-color.afw', 28, 'u1', 4)
        h, w = native.shape
        border = int(np.ceil(min(h, w)*.02))
        interior = np.zeros((h, w), bool)
        interior[border:-border, border:-border] = True
        valid = np.isfinite(native) & (native >= 0) & (native <= 1)
        known = color[..., 3] != 0
        # 1% relative view-depth plus quantization is a diagnostic threshold;
        # this does not certify native visibility or disocclusion correctness.
        vp = np.frombuffer((source/'target-camera.bin').read_bytes(), '<f4')[:16].reshape(4, 4, order='F')
        infinity = np.dot(vp[2, :3], vp[3, :3])/np.dot(vp[3, :3], vp[3, :3])
        tolerance = 2*np.finfo(np.float32).eps + .01*np.maximum(infinity-native, 0)

        def score(region):
            region = region & valid
            count = int(region.sum())
            def measure(mask):
                pixels = int((mask & region).sum())
                return dict(pixels=pixels, percent=100*pixels/count if count else None)
            return dict(pixels=count, unknown=measure(~known), current=measure(color[..., 3] == 255),
                        history=measure(known & (color[..., 3] < 255)),
                        tooNear=measure(known & (depth < native-tolerance)),
                        tooFar=measure(known & (depth > native+tolerance)))
        rgb_error = np.abs(color[..., :3].astype(np.int16)-hand_color[..., :3])
        covered_hands = hands & known
        # Withheld target depth is allowed ONLY in this CPU audit to distinguish
        # conservative rejection from content outside the source view. Neither
        # these coordinates nor the resulting visibility classification go to GPU.
        sc = np.frombuffer((source/'stereo-constants.bin').read_bytes(), '<f4')
        inverse = np.linalg.inv(sc[:16].reshape(4, 4).astype(np.float64))
        yy, xx = np.nonzero(hands & valid)
        z = native[yy, xx].astype(np.float64)
        distance = sc[18]*sc[19]/(sc[19]-z*(sc[19]-sc[18]))
        tx = sc[20]+(sc[21]-sc[20])*(xx+.5)/w
        ty = sc[22]+(sc[23]-sc[22])*(yy+.5)/h
        position = np.stack([tx*distance, ty*distance, -distance, np.ones_like(z)], axis=0)
        projected = inverse @ position
        uvx = (projected[0]/-projected[2]-sc[24])/(sc[25]-sc[24])
        uvy = (projected[1]/-projected[2]-sc[26])/(sc[27]-sc[26])
        uvx = np.where(sc[34] != 0, 1-uvx, uvx)
        uvy = np.where(sc[35] != 0, 1-uvy, uvy)
        in_view = (uvx >= 0) & (uvx < 1) & (uvy >= 0) & (uvy < 1) & (projected[2] < 0)
        safe_view = in_view & (uvx*w >= border+.5) & (uvx*w < w-border-.5) & (uvy*h >= border+.5) & (uvy*h < h-border-.5)
        missing_hands = ~known[yy, xx]
        hand_reach = dict(nativeHandPixels=int(len(xx)), outsideRealView=int((~in_view).sum()),
                          insideExcludedColorBorder=int((in_view & ~safe_view).sum()),
                          unknownOutsideRealView=int((missing_hands & ~in_view).sum()),
                          unknownInsideExcludedColorBorder=int((missing_hands & in_view & ~safe_view).sum()),
                          unknownInsideSafeView=int((missing_hands & safe_view).sum()))
        oracle = json.loads((source/'oracle.json').read_text()) if (source/'oracle.json').exists() else None
        reference_scores = None
        if oracle:
            assert oracle['fullNativeColorOracle']
            reference_scores = {}
            for label, region in [('all', valid), ('world', valid & ~hands), ('interiorWorld', valid & ~hands & interior)]:
                covered = region & known
                same_surface = covered & (np.abs(depth-native) <= tolerance)
                reference_scores[label] = dict(coveredPixels=int(covered.sum()),
                    coveredRGBMAE=float(rgb_error[covered].mean()) if covered.any() else None,
                    sameDepthPixels=int(same_surface.sum()),
                    sameDepthRGBMAE=float(rgb_error[same_surface].mean()) if same_surface.any() else None)
        rows.append(dict(name=name, fullNativeColorOracle=bool(oracle), referenceRGB=reference_scores,
                         all=score(np.ones_like(hands)), world=score(~hands),
                         interiorWorld=score(interior & ~hands), hands=score(hands),
                         handSourceReach=hand_reach,
                         coveredHandRGBMAE=float(rgb_error[covered_hands].mean()) if covered_hands.any() else None,
                         coveredHandExactRGB=int((covered_hands & (rgb_error == 0).all(axis=-1)).sum()),
                         currentCovered=int((current[..., 3] != 0).sum()),
                         historyCovered=int((history[..., 3] != 0).sum()),
                         colorSHA256=hashlib.sha256((result/'finished-color.afw').read_bytes()).hexdigest()))
    return dict(schema=2, currentPartnerGPUInputs=0, deployed=False, samples=rows,
                limitations='Native partner depth/mask/color only read on CPU after reconstruction. Full-native world color exists only on samples marked fullNativeColorOracle. No UI reconstruction, mono engine visibility, image-equivalence or whole-game performance validation. Unknown pixels are retained, not hidden by invented color. Capture intervals may include readback hitches. Standalone warp timings omit game rendering and runtime integration.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('replay', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    data = report(args.capture, args.replay)
    args.output.write_text(json.dumps(data, indent=2)+'\n')
    for sample in data['samples']:
        print(sample['name'], json.dumps({key: {metric: round(sample[key][metric]['percent'], 3)
              for metric in ('unknown', 'tooNear', 'tooFar')} for key in ('world', 'interiorWorld', 'hands')}))
