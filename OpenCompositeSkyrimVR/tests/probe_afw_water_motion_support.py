"""Read-only audit of captured water geometry-motion eligibility."""
import json
import numpy as np
from analyze_afw_remaining_error import ART
from probe_afw_material_correspondence import load
from probe_afw_history_filters import between, project


def main():
    out = ART/'v322-offline-quality/motion-support'; out.mkdir(parents=True, exist_ok=True)
    report = []
    for folder in sorted((ART/'v316-direct-render-benchmark/runtime/captures').glob('native-fed-*')):
        r, plane = load(folder); fs = {f['name']: f for f in r['files']}
        for name, camera in [('history', r['historyCamera']), ('source', r['reconstruction']['camera']['cameras'][r['realEye']])]:
            f = fs[name+'_motion']; assert f['format'] == 34
            game = np.memmap(folder/f['file'], np.float16, 'r', shape=(f['height'], f['width'], 2))
            depth = plane(name+'_depth'); water = plane(name+'_water'); h, w = depth.shape
            previous = dict(vp=camera['previousVP'], origin=camera['previousOrigin'])
            m = between(camera, previous); bands = []
            for y in range(1100, 1700, 100):
                yy, xx = np.mgrid[y:y+100, 120:w-120]; uv = np.stack([(xx+.5)/w, (yy+.5)/h], -1)
                crop = (slice(y, y+100), slice(120, w-120)); at, _ = project(uv, depth[crop], m)
                mv = (at-uv)*[w, h]; residual = game[crop].astype(float)*[w, h]-mv
                squared = np.sum(residual**2, -1); good = squared <= np.maximum(.25, .0025*np.sum(mv**2, -1))
                wet = water[crop][..., 2]>1
                bands.append(dict(y=y, pixels=int(wet.sum()), rejectedPercent=float((~good[wet]).mean()*100),
                    residualPercentiles=np.percentile(np.sqrt(squared[wet]), [50, 90, 99]).tolist(),
                    cameraMotionMedian=float(np.median(np.linalg.norm(mv[wet], axis=-1)))))
            report.append(dict(capture=folder.name, source=name, bands=bands)); print(json.dumps(report[-1]), flush=True)
    (out/'report.json').write_text(json.dumps(report, indent=2)+'\n')


if __name__ == '__main__': main()
