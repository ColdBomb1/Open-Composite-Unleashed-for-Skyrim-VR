"""Reproduce the hypothetical source visibility union from runtime mask records.

No rendering savings or post-filter certificate is inferred from geometry.
"""
import argparse
import json
import math
from pathlib import Path
from afw_finished_compare_report import fields


def cross(a, b, c):
    return (b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])


def hull(points):
    points = sorted(set(points))
    def half(seq):
        result = []
        for p in seq:
            while len(result) >= 2 and cross(result[-2], result[-1], p) <= 0:
                result.pop()
            result.append(p)
        return result
    return half(points)[:-1] + half(reversed(points))[:-1]


def clip(polygon, a, b):
    result = []
    if not polygon:
        return result
    previous = polygon[-1]; pd = cross(a, b, previous)
    for current in polygon:
        cd = cross(a, b, current)
        if (pd >= 0) != (cd >= 0):
            t = pd/(pd-cd)
            result.append((previous[0]+t*(current[0]-previous[0]), previous[1]+t*(current[1]-previous[1])))
        if cd >= 0:
            result.append(current)
        previous, pd = current, cd
    return result


def project(p, matrix, depth, source):
    v = (p[0], p[1], -1, 1/depth if math.isfinite(depth) else 0)
    q = [sum(matrix[r*4+c]*v[c] for c in range(4)) for r in range(3)]
    if q[2] >= -1e-9:
        raise ValueError('Nonpositive forward direction')
    l, r, u, d = source
    return ((q[0]/-q[2]-l)/(r-l), (u-q[1]/-q[2])/(u-d))


def vector(text, count, kind=float):
    value = tuple(kind(x) for x in text.split(','))
    if len(value) != count or not all(math.isfinite(x) for x in value):
        raise ValueError('Invalid vector')
    return value


def report(text):
    rows = {e: dict(vertices={}, triangles={}, transform={}) for e in (0, 1)}
    reasons, complete = [], 0
    try:
        for line in text.splitlines():
            if 'AFW Visibility V121 ' not in line:
                continue
            f = fields(line)
            if 'unavailable' in line or ' rejected ' in line:
                reasons.append('Runtime mask unavailable or rejected')
            if ' complete=1 ' in line:
                complete += 1
                if (f.get('renderingChanges'), f.get('filterCertified'), f.get('imageReadback')) != ('0', '0', '0'):
                    raise ValueError('Wrong observation scope')
            for kind in ('input', 'vertex', 'triangle', 'transform', 'plan'):
                if f'AFW Visibility V121 {kind} ' not in line:
                    continue
                eye = int(f['eye'])
                if eye not in rows:
                    raise ValueError('Invalid eye')
                row = rows[eye]
                if kind in ('input', 'plan'):
                    if kind in row:
                        raise ValueError('Duplicate witness')
                    if f.get('renderingChanges') != '0' or f.get('filterCertified') != '0':
                        raise ValueError('Wrong observation scope')
                    row[kind] = f
                else:
                    target = row[{'transform': 'transform', 'vertex': 'vertices', 'triangle': 'triangles'}[kind]]
                    key = int(f['row' if kind == 'transform' else 'index'])
                    if key in target or key < 0:
                        raise ValueError('Duplicate or negative geometry identity')
                    target[key] = vector(f['value' if kind == 'transform' else 'xy' if kind == 'vertex' else 'vertices'],
                                         4 if kind == 'transform' else 2 if kind == 'vertex' else 3,
                                         int if kind == 'triangle' else float)
        if complete != 1:
            raise ValueError('Incomplete runtime geometry observation')
        for eye, row in rows.items():
            f, plan = row['input'], row['plan']
            vertices, indices = int(f['vertices']), int(f['indices'])
            if indices <= 0 or indices > 49152 or indices % 3 or vertices < 3 or vertices > 8192 or set(row['vertices']) != set(range(vertices)) or set(row['triangles']) != set(range(indices//3)) or set(row['transform']) != set(range(4)):
                raise ValueError('Incomplete indexed mask or transform')
            source = tuple(int(x) for x in f['source'].split('x'))
            display = tuple(int(x) for x in f['display'].split('x'))
            if len(source) != 2 or len(display) != 2 or min(*source, *display) <= 0 or f.get('grid') != 'recommended' or plan.get('actualHeadsetGeometry') != '1':
                raise ValueError('Invalid mask grid or provenance')
            row['fov'] = vector(f['renderFov'], 4)
            row['displayFov'] = vector(f['displayFov'], 4)
            for l, r, u, d in (row['fov'], row['displayFov']):
                if l >= r or u <= d:
                    raise ValueError('Invalid FOV')
            row['depth'], row['halo'] = float(f['minimumDepth']), int(f['filterHaloPixels'])
            if not math.isfinite(row['depth']) or row['depth'] <= 0 or row['halo'] < 0:
                raise ValueError('Invalid coverage depth or filter halo')
            row['matrix'] = tuple(x for i in range(4) for x in row['transform'][i])
            if any(abs(x) > 1e-10 for x in row['matrix'][12:15]) or abs(row['matrix'][15]-1) > 1e-10:
                raise ValueError('Nonaffine mask transform')
            l, r, u, d = row['displayFov']
            for tri in row['triangles'].values():
                if any(i not in row['vertices'] for i in tri):
                    raise ValueError('Invalid mask triangle index')
                p = [row['vertices'][i] for i in tri]
                if abs(cross(*p)) <= 1e-15 or any(x < l-1e-6 or x > r+1e-6 or y < d-1e-6 or y > u+1e-6 for x, y in p):
                    raise ValueError('Invalid visible triangle')
            row['size'] = source
        identity = tuple(float(r == c) for r in range(4) for c in range(4))
        summaries = {}
        for eye, row in rows.items():
            w, h = row['size']; points = []
            dx, dy = (row['halo']+1)/w, (row['halo']+1)/h
            for physical, mask in rows.items():
                matrix = identity if physical == eye else row['matrix']
                for tri in mask['triangles'].values():
                    for i in tri:
                        for depth in (row['depth'], math.inf):
                            x, y = project(mask['vertices'][i], matrix, depth, row['fov'])
                            points.extend((x+a, y+b) for a in (-dx, dx) for b in (-dy, dy))
            visible = hull(points)
            polygon = [(0, 0), (1, 0), (1, 1), (0, 1)]
            for i, a in enumerate(visible):
                polygon = clip(polygon, a, visible[(i+1) % len(visible)])
            area = abs(sum(p[0]*polygon[(i+1)%len(polygon)][1]-p[1]*polygon[(i+1)%len(polygon)][0] for i, p in enumerate(polygon)))*.5
            hidden = max(0, 1-area)
            printed = float(row['plan']['hiddenFraction'])
            if not math.isfinite(printed) or not 0 <= printed <= 1 or abs(hidden-printed) > 3e-7:
                raise ValueError('Runtime geometry fraction does not reproduce')
            if len(visible) != int(row['plan']['hullVertices']):
                raise ValueError('Runtime hull does not reproduce')
            summaries[eye] = dict(hiddenFraction=printed, reproducedHiddenFraction=hidden,
                                  sourceRecommended=w, heightRecommended=h, vertices=len(row['vertices']),
                                  triangles=len(row['triangles']), hypotheticalFilterHaloPixels=row['halo'])
    except (KeyError, ValueError, OverflowError, ZeroDivisionError) as error:
        reasons.append(str(error)); summaries = {}
    return dict(complete=not reasons, reasons=sorted(set(reasons)), eyes=summaries,
                actualHeadsetGeometry=bool(summaries), filterCertified=False, renderingChanges=False,
                gpuSavingsMeasured=False, imageReadback=False,
                limitation='Static geometric opportunity only; hypothetical filter halo, no exposure/transparency/stencil/mask-lifetime certificate.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backend_log', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = report(args.backend_log.read_text(encoding='utf-8-sig', errors='replace'))
    args.output.write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(result, indent=2))
    return 0 if result['complete'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
