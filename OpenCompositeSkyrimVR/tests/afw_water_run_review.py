"""Measure a collected shoreline run against its same-frame native references.

This reads recorded generated pixels; it does not render a replacement, deploy,
or certify perceived depth. The native partner is a scoring reference only.
"""
import argparse
import json
from pathlib import Path

import numpy as np

from afw_water_color_proof import domain
from afw_water_disparity_analysis import alignment
from afw_water_motion_analysis import analyze as motion_analysis
from verify_afw_compact_boundaries import sha


def review(base):
    base = Path(base).resolve()
    read = lambda p: json.loads(p.read_text())
    assert read(base / 'selected-eye-report.json')['complete']
    frames = []
    for log in sorted((base / 'runtime').glob('*/compact-scene.jsonl')):
        run = log.parent
        rows = [json.loads(line) for line in log.open()]
        warps = {r['frame']: r for r in rows if r.get('event') == 'finished_frame_warp'}
        for evidence in rows:
            if evidence.get('event') != 'finished_water_evidence_files':
                continue
            number, eye = evidence['frame'], evidence['eye']
            warp = warps[number]
            assert warp['sourceEye'] == eye and warp['waterDetail']['applied']
            p = warp['parameters']
            f = dict(frame=number, eye=eye, width=evidence['width'], height=evidence['height'],
                     **p, inverse=np.linalg.inv(np.asarray(p['transform']).reshape(4, 4)).flatten().tolist())
            for name, folder, plane, index in (
                ('depth', 'finished-frames', 'depth', eye),
                ('world', 'finished-frames', 'world', eye),
                ('mask', 'water-evidence', 'coverage', eye),
                ('opaque', 'water-evidence', 'opaque-depth', eye),
                ('warped', 'warped-frames', 'world', 1-eye),
                ('warpedDepth', 'warped-frames', 'depth', 1-eye),
                ('native', 'submission-frames', 'native', 1-eye),
            ):
                path = run / folder / f'{number}-eye{index}-{plane}.bin'
                f[name] = dict(path=str(path), sha256=sha(path))
            actual, native, water, path, *_ = domain(f)
            player_path = run / 'player-frames' / f'{number}-player.bin'
            player = np.fromfile(player_path, dtype='u1').reshape(f['height'], f['width'], 4)
            # The current generated player is a separate foreground layer.
            # Its pixels cannot score the world-only water image.
            water &= player[:, :, 3] == 0
            residual = alignment(native, actual, water, path)
            errors = abs(actual[:, :, :3].astype('i2')-native[:, :, :3].astype('i2')).max(2)
            groups = {}
            cutoff = warp['waterDetail']['cutoffGameUnits']
            for name, use in (('shore', water & (path < 64)), ('deep', water & (path >= cutoff))):
                groups[name] = dict(pixels=int(use.sum()), meanMaxRGB=float(errors[use].mean()) if use.any() else None)
            frame = dict(run=run.name, frame=number, sourceEye=eye, targetEye=1-eye,
                         opticalControls=warp['waterDetail']['source']['optics'], alignment=residual,
                         groups=groups, inputs=f, playerExclusion=dict(path=str(player_path), sha256=sha(player_path)))
            frames.append(frame)
            print(number, eye, {k: v for k, v in residual.items() if k != 'points'}, flush=True)
    assert len(frames) == 2 and {f['sourceEye'] for f in frames} == {0, 1}
    report = dict(frames=frames, waterMotion=motion_analysis(base),
                  renderingInputsFromNative=0, diagnosticOnly=True, qualityCertified=False,
                  performanceMeasured=False, scope='Recorded current-world water, excluding the generated player; same-frame native references for scoring only')
    out = base / 'shore-run-review'
    out.mkdir(exist_ok=True)
    report['analysisSource'] = dict(path=str(Path(__file__).resolve()), sha256=sha(Path(__file__)))
    (out / 'result.json').write_text(json.dumps(report, indent=2)+'\n')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    review(parser.parse_args().base)
