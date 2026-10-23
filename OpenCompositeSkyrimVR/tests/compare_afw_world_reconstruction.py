"""Score source-only reconstruction changes against CPU-only native references."""
import argparse
import json
from pathlib import Path
import numpy as np
from audit_afw_source_canvas_capture import texture


def compare(inputs, baseline, candidate, output):
    rows = []
    for name in (inputs/'gpu-inputs/cases.txt').read_text().splitlines():
        ref = inputs/'cpu-reference'/name
        meta = json.loads((ref/'metadata.json').read_text())
        native = texture(ref/'target-color.afw', (28,))[:, :, :3].astype('i2')
        nd = texture(ref/'target-depth.afw', (41,))[:, :, 0]
        world = texture(ref/'target-player-mask.afw', (62,))[:, :, 0] == 0
        a = texture(baseline/name/'finished-color.afw', (28,))
        b = texture(candidate/name/'finished-color.afw', (28,))
        ad = texture(baseline/name/'finished-depth.afw', (41,))[:, :, 0]
        bd = texture(candidate/name/'finished-depth.afw', (41,))[:, :, 0]
        infinity = meta['sourceDepthFar']/(meta['sourceDepthFar']-meta['sourceDepthNear'])
        tolerance = 2*np.finfo(np.float32).eps + .01*np.maximum(infinity-nd, 0)
        ak, bk = a[:, :, 3] != 0, b[:, :, 3] != 0
        am, bm = abs(ad-nd) <= tolerance, abs(bd-nd) <= tolerance
        added = world & ~ak & bk
        valid_added = added & bm
        err = abs(b[:, :, :3].astype('i2')-native)
        count = lambda m: int((world & m).sum())
        rows.append(dict(name=name, worldPixels=count(world), unknownBefore=count(~ak), unknownAfter=count(~bk),
                         wrongBefore=count(ak & ~am), wrongAfter=count(bk & ~bm),
                         recoveredMatchingDepth=count(added & bm), recoveredWrongDepth=count(added & ~bm),
                         knownCorrectBecameWrong=count(ak & am & bk & ~bm), lostCoverage=count(ak & ~bk),
                         addedRGBMAE=float(err[added].mean()) if added.any() else None,
                         addedMatchingDepthRGBMAE=float(err[valid_added].mean()) if valid_added.any() else None))
    totals = {k: sum(r[k] for r in rows) for k, v in rows[0].items() if isinstance(v, int)}
    output.write_text(json.dumps(dict(cases=rows, totals=totals, nativeReferenceCPUOnly=True,
                                     performanceRepresentative=False), indent=2)+'\n')
    print(json.dumps(totals, indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('inputs', 'baseline', 'candidate', 'output'):
        p.add_argument(name, type=Path)
    a = p.parse_args(); compare(a.inputs, a.baseline, a.candidate, a.output)
