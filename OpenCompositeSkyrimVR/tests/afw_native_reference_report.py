"""Validate ordinary-native intervals and compare with a completed canvas run.

The runs are sequential, not an interleaved ordinary-native/AFW experiment.
GPU timestamp intervals include command-queue idle and exclude pre-player work.
"""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path

from afw_finished_compare_report import METRICS, fields, stats


def report(backend, input_log, minimum=200):
    reasons, receipts, outputs, rows, seen = [], [], {}, defaultdict(list), set()
    rejected = Counter()
    for line in input_log.splitlines():
        if 'AFW EngineEye unexpected' in line or 'observer failure' in line:
            reasons.append('Engine observer failure')
        if 'AFW FinishedPipeline V113 frame_begin' in line or 'AFW SceneEye sample ' in line:
            reasons.append('Selected-eye policy was active during native reference')
    if 'AFW FinishedScene V118 native_owner ' not in input_log:
        reasons.append('Native player-view owner not verified')
    for line in backend.splitlines():
        if 'AFW NativeCompare V119 STOPPED' in line:
            reasons.append('Native reference stopped')
        if 'AFW NativeCompare V119 phase=' in line:
            receipts.append(fields(line))
        if 'AFW NativeOutput V119 eye=' in line:
            f = fields(line)
            try:
                eye = int(f['eye'])
                size = tuple(int(x) for x in f['source'].split('x'))
                output = tuple(int(x) for x in f['output'].split('x'))
                crop = tuple(int(x) for x in f['crop'].split(','))
                fov = tuple(float(x) for x in f['fov'].split(','))
                if (eye not in (0, 1) or eye in outputs or len(size) != 2 or min(size) <= 0 or
                        size != output or crop != (0, 0, *size) or len(fov) != 4 or
                        not all(math.isfinite(x) for x in fov) or fov[0] >= fov[1] or
                        fov[2] == fov[3] or (f.get('originalStereo'), f.get('canvas'), f.get('skip'), f.get('reducedDraws'), f.get('postprocess')) != ('1', '0', '0', '0', 'original')):
                    reasons.append('Invalid native source/display witness')
                else:
                    outputs[eye] = dict(width=size[0], height=size[1], fov=fov)
            except (KeyError, ValueError):
                reasons.append('Malformed native output witness')
        if 'AFW NativeTiming V119 sample ' not in line:
            continue
        try:
            f = fields(line)
            sequence, phase, ordinal = (int(f[k]) for k in ('seq', 'phase', 'ordinal'))
            if f.get('valid') != '1' or f.get('disjoint') != '0' or f.get('reason') != '0':
                rejected['invalid_query'] += 1
                continue
            if (phase not in (0, 1) or sequence <= 0 or ordinal <= 0 or sequence in seen or
                    f.get('mode') != 'ordinary_native' or f.get('reference') != 'ordinary_native' or f.get('markers') != '481'):
                reasons.append('Invalid native timing identity or boundaries')
                continue
            seen.add(sequence)
            values = {k: float(f[k]) for k in METRICS}
            if (not all(math.isfinite(v) and v >= 0 for v in values.values()) or not 0 < values['totalMs'] < 200 or
                    abs(sum(values[k] for k in METRICS[:-1]) - values['totalMs']) > .000004 or values['boundaryCopiesMs'] != 0):
                reasons.append('Invalid native interval partition')
                continue
            if f.get('settle') not in ('0', '1') or (ordinal <= 120) != (f['settle'] == '1'):
                reasons.append('Native settling receipt mismatch')
                continue
            if f['settle'] == '1':
                rejected['settling'] += 1
                continue
            rows[phase].append(values)
        except (KeyError, ValueError, OverflowError):
            reasons.append('Malformed native interval')
    try:
        if [(int(f['phase']), int(f['frames']), int(f['completed'])) for f in receipts] != [(0, 0, 0), (1, 512, 0), (2, 1024, 1)]:
            reasons.append('Native complete-pair schedule incomplete or duplicated')
    except (KeyError, ValueError):
        reasons.append('Malformed native schedule')
    if set(outputs) != {0, 1} or outputs.get(0, {}).get('width') != outputs.get(1, {}).get('width') or outputs.get(0, {}).get('height') != outputs.get(1, {}).get('height'):
        reasons.append('Both matching native output grids not verified')
    for phase in (0, 1):
        if len(rows[phase]) < minimum:
            reasons.append(f'Insufficient settled native samples in phase {phase}')
    phases = {str(p): {k: stats([r[k] for r in rr]) for k in METRICS} for p, rr in rows.items() if rr}
    combined = [r for rr in rows.values() for r in rr]
    metrics = {k: stats([r[k] for r in combined]) for k in METRICS} if combined else {}
    drift = None
    if set(phases) == {'0', '1'}:
        a, b = (phases[str(p)]['totalMs']['median'] for p in (0, 1))
        drift = 100 * abs(a - b) / max(a, b)
    return dict(version='V119', complete=not reasons, reasons=sorted(set(reasons)),
                reference='ordinary_native', boundary='native_player_view_entry_to_second_XR_image_queued',
                includesGPUQueueIdle=True, includesPrePlayerWork=False, appGPUBusyTime=False,
                acceptedV93Comparison=False, outputs=outputs, phases=phases, metrics=metrics,
                driftPercent=drift, driftWarning=drift is not None and drift > 10, rejected=dict(rejected))


def compare(native, canvas, canvas_backend):
    """Reject unequal output and incomplete runs; label the sequential scope."""
    reasons = []
    if not native.get('complete') or native.get('driftWarning'):
        reasons.append('Native run incomplete or drifting')
    if not canvas.get('complete') or canvas.get('driftWarning'):
        reasons.append('Canvas run incomplete or drifting')
    if (canvas.get('reference'), canvas.get('boundary')) != ('native_stereo_on_AFW_overscan_canvas', native.get('boundary')):
        reasons.append('Canvas reference or GPU boundary differs')
    crops, plans = {}, {}
    for line in canvas_backend.splitlines():
        if 'AFW Canvas V96: eye=' in line:
            try:
                f = fields(line)
                eye, fov = int(f['eye']), tuple(float(x) for x in f['fov'].split(','))
                if eye in plans or eye not in (0, 1) or len(fov) != 4 or not all(math.isfinite(x) for x in fov) or fov[0] >= fov[1] or fov[2] <= fov[3]:
                    reasons.append('Ambiguous canvas projection witness')
                else:
                    plans[eye] = fov
            except (KeyError, ValueError):
                reasons.append('Malformed canvas projection witness')
        if 'AFW Canvas V96 R3: submitted eye=' in line:
            try:
                f = fields(line)
                eye, crop = int(f['eye']), tuple(int(x) for x in f['crop'].split(','))
                grid = tuple(int(x) for x in f['actual'].split('x'))
                if eye in crops or eye not in (0, 1) or len(crop) != 4 or len(grid) != 2 or min(grid) <= 0 or min(crop) < 0 or crop[0]+crop[2] > grid[0] or crop[1]+crop[3] > grid[1]:
                    reasons.append('Ambiguous canvas output witness')
                else:
                    crops[eye] = (crop, grid)
            except (KeyError, ValueError):
                reasons.append('Malformed canvas output witness')
    outputs = {int(k): v for k, v in native.get('outputs', {}).items()}
    if set(crops) != {0, 1} or set(outputs) != {0, 1} or any(crops[e][0][2:] != (outputs[e]['width'], outputs[e]['height']) for e in set(crops) & set(outputs)):
        reasons.append('Native and canvas visible output dimensions differ')
    fov_differences = {}
    if set(plans) != {0, 1}:
        reasons.append('Both canvas projection witnesses missing')
    for eye in set(plans) & set(crops) & set(outputs):
        l, r, u, d = plans[eye]
        (x, y, w, h), (sw, sh) = crops[eye]
        dx, dy = (r-l)/sw, (u-d)/sh
        displayed = (l+x*dx, l+(x+w)*dx, u-y*dy, u-(y+h)*dy)
        nl, nr, nu, nd = outputs[eye]['fov']
        # Vertical image flips change ordering, not the represented frustum.
        cu, cd = max(displayed[2:]), min(displayed[2:])
        nu, nd = max(nu, nd), min(nu, nd)
        px, py = (nr-nl)/outputs[eye]['width'], (nu-nd)/outputs[eye]['height']
        error = max(abs(displayed[0]-nl)/px, abs(displayed[1]-nr)/px, abs(cu-nu)/py, abs(cd-nd)/py)
        fov_differences[eye] = error
        # ResolveSubmittedEye rounds a canvas crop outward. Accept at most one
        # native pixel of fringe, plus float/log precision, not a changed FOV.
        if not math.isfinite(error) or error > 1.01:
            reasons.append('Native and canvas visible FOV differ beyond crop rounding')
    comparison = None
    if not reasons:
        n = native['metrics']['totalMs']['median']
        c = canvas['modes']['canvas_native']['totalMs']['median']
        a = canvas['modes']['finished_afw']['totalMs']['median']
        comparison = dict(ordinaryNativeIntervalMs=n, canvasNativeIntervalMs=c, finishedAFWIntervalMs=a,
                          canvasOverheadMs=c-n, finishedAFWSavedMs=n-a,
                          finishedAFWReductionPercent=100*(n-a)/n)
    return dict(complete=not reasons, reasons=sorted(set(reasons)), comparison=comparison,
                sequentialRuns=True, sceneMatchAutomaticallyVerified=False, equalVisibleDimensions=set(crops)==set(outputs)=={0, 1} and not any('dimensions' in x for x in reasons),
                visibleFovDifferencePixels=fov_differences, fovWithinOnePixelCropRounding=set(fov_differences)=={0, 1} and max(fov_differences.values())<=1.01,
                appGPUBusyTime=False, acceptedV93Comparison=False,
                limitation='Separate process runs; output dimensions and FOV (within outward crop rounding) checked. Scene equality requires user confirmation. Intervals include queue idle and exclude pre-player work.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backend_log', type=Path)
    parser.add_argument('input_log', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--canvas-report', type=Path)
    parser.add_argument('--canvas-backend-log', type=Path)
    args = parser.parse_args()
    r = report(args.backend_log.read_text(encoding='utf-8-sig', errors='replace'), args.input_log.read_text(encoding='utf-8-sig', errors='replace'))
    if args.canvas_report:
        if not args.canvas_backend_log:
            parser.error('--canvas-backend-log is required with --canvas-report')
        r['sequentialComparison'] = compare(r, json.loads(args.canvas_report.read_text()), args.canvas_backend_log.read_text(encoding='utf-8-sig', errors='replace'))
    args.output.write_text(json.dumps(r, indent=2) + '\n')
    print(json.dumps(r, indent=2))
    return 0 if r['complete'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
