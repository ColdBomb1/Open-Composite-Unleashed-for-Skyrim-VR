"""Measure water history support from recorded geometry, without target color.

This diagnoses the existing center-depth visibility test; it does not authorize
new coverage or alter any captured input or runtime program.
"""
import json
import numpy as np
from analyze_afw_remaining_error import ART, box
from probe_afw_material_correspondence import load, mapped, sample
from probe_afw_history_filters import between, project


def main():
    out = ART / 'v322-offline-quality/visibility'
    out.mkdir(parents=True, exist_ok=True)
    reports = []
    for folder in sorted((ART / 'v316-direct-render-benchmark/runtime/captures').glob('native-fed-*')):
        r, p = load(folder)
        depth = p('warped_depth'); h, w = depth.shape
        cameras = r['reconstruction']['camera']['cameras']
        x, y, cw, ch = (650 if r['targetEye'] == 0 else 0), 1150, 1800, 600
        yy, xx = np.mgrid[y:y+ch, x:x+cw]
        uv = np.stack([(xx+.5)/w, (yy+.5)/h], -1)
        crop = (slice(y, y+ch), slice(x, x+cw))
        cu, expected = project(uv, depth[crop], between(cameras[r['targetEye']], cameras[r['realEye']]))
        hu, _ = mapped(uv, depth[crop], cameras[r['targetEye']], r['historyCamera'], p('history_depth'))
        z = p('source_depth')
        wet = (sample(p('source_water'), cu)[..., 2] > 1) & (sample(p('history_water'), hu)[..., 2] > 1)
        wet = box(wet.astype(float), 8) > .99999
        wet &= np.all(p('warped_world')[crop][..., :3] == p('warped_player_composite')[crop][..., :3], -1)
        pixel = cu*[w, h]-.5; base = np.floor(pixel).astype(int); f = pixel-base
        taps = {}
        for j in range(2):
            for i in range(2):
                q = np.clip(base+[i, j], 0, [w-1, h-1]); taps[i, j] = z[q[..., 1], q[..., 0]]
        gradient = np.stack([taps[1, 0]-taps[0, 0], taps[0, 1]-taps[0, 0]], -1)
        tol = 2.3841858e-7 + .01*np.maximum(1-expected, 0)
        support = np.zeros_like(expected); corrected = np.zeros_like(expected)
        for (i, j), d in taps.items():
            weight = (f[..., 0] if i else 1-f[..., 0])*(f[..., 1] if j else 1-f[..., 1])
            support += (d <= expected+tol)*weight
            plane = expected + np.sum((np.array([i, j])-f)*gradient, -1)
            corrected += (d <= plane+tol)*weight
        bands = []
        for dy in range(0, ch, 100):
            cut = (slice(dy, dy+100), slice(None)); m = wet[cut]
            bands.append(dict(y=y+dy, pixels=int(m.sum()),
                centerDepthRejectPercent=float((support[cut][m] < .5).mean()*100),
                localPlaneRejectPercent=float((corrected[cut][m] < .5).mean()*100),
                normalizedSlopeMedian=float(np.median(np.linalg.norm(gradient[cut][m], axis=-1)/tol[cut][m]))))
        reports.append(dict(capture=folder.name, bands=bands))
        print(json.dumps(reports[-1]), flush=True)
    (out/'report.json').write_text(json.dumps(dict(nativeTargetColorUsed=False, captures=reports), indent=2)+'\n')


if __name__ == '__main__':
    main()
