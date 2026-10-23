"""CPU-only attribution of V96 reconstruction holes using withheld native depth.

This audit never supplies target pixels to reconstruction. It distinguishes
missing source visibility from conservative reconstruction rejection. Agreement
is approximate at silhouettes because native rasterization and eye shading
differ. Matching depth alone does not establish matching UI or ownership.
"""
import argparse
import json
from pathlib import Path
import struct
import numpy as np
from PIL import Image
from audit_afw_source_canvas_capture import texture


LABELS = ('invalid', 'outside', 'color_guard', 'visible_surface',
          'partial_surface', 'occluded', 'farther_or_discontinuity')
PALETTE = np.array([[0, 0, 0], [255, 60, 30], [255, 150, 0],
                    [40, 210, 70], [220, 220, 0], [240, 0, 240],
                    [0, 170, 255]], dtype='u1')


def classify(target_depth, source_depth, params, first_row=0, target_height=None):
    """Classify a target depth strip; transforms are source -> target view space."""
    p = struct.unpack('<24fII6f8I', params)
    transform = np.linalg.inv(np.array(p[:16]).reshape(4, 4))
    sf, tf = np.array(p[16:20]), np.array(p[20:24])
    width, height, near, far, flip_x, flip_y = p[24:30]
    assert target_depth.shape[1] == width and (target_height or height) == height
    border, sw, sh = p[34], p[36], p[37]
    assert source_depth.shape == (sh, sw)
    h = target_depth.shape[0]
    u = (np.arange(width, dtype='f8')+.5)/width
    v = (np.arange(first_row, first_row+h, dtype='f8')+.5)/height
    sky = target_depth == 1
    distance = near*far/(far-target_depth.astype('f8')*(far-near))
    distance[sky] = 1
    point = np.empty((h, width, 4))
    point[:, :, 0] = (tf[0]+(tf[1]-tf[0])*u)*distance
    point[:, :, 1] = (tf[2]+(tf[3]-tf[2])*v[:, None])*distance
    point[:, :, 2] = -distance
    point[:, :, 3] = ~sky
    source = point @ transform.T
    forward = -source[:, :, 2]
    with np.errstate(invalid='ignore', divide='ignore'):
        uv = (source[:, :, :2]/forward[:, :, None]-sf[[0, 2]])/(sf[[1, 3]]-sf[[0, 2]])
        expected = (far-near*far/forward)/(far-near)
    uv = uv*(1-2*np.array([flip_x, flip_y]))+np.array([flip_x, flip_y])
    expected[sky] = 1
    valid = np.isfinite(uv).all(axis=-1) & (forward > 0) & np.isfinite(expected)
    valid &= np.isfinite(target_depth) & (target_depth >= 0) & (target_depth <= 1)
    outside = valid & ((uv < 0).any(axis=-1) | (uv >= 1).any(axis=-1))
    coords = np.nan_to_num(uv, nan=-2, posinf=-2, neginf=-2)*[sw, sh]-.5
    base = np.floor(np.clip(coords, -1e7, 1e7)).astype('i4')
    fraction = coords-base
    support = np.zeros((h, width))
    match = np.zeros_like(support)
    closer = np.zeros_like(support)
    # Match the gather's depth tolerance, while preserving clear-depth identity.
    tolerance = 2*np.finfo(np.float32).eps+.01*np.maximum(1-expected, 0)
    for dy in range(2):
        for dx in range(2):
            x, y = base[:, :, 0]+dx, base[:, :, 1]+dy
            usable = (x >= border) & (x < sw-border) & (y >= border) & (y < sh-border)
            d = source_depth[np.clip(y, 0, sh-1), np.clip(x, 0, sw-1)]
            weight = (fraction[:, :, 0] if dx else 1-fraction[:, :, 0])*(fraction[:, :, 1] if dy else 1-fraction[:, :, 1])
            weight = np.where(usable, weight, 0)
            support += weight
            same = np.where(sky, d == 1, (d < 1) & (np.abs(d-expected) <= tolerance))
            match += weight*same
            closer += weight*((d < expected-tolerance) | (sky & (d < 1)))
    labels = np.full((h, width), 6, dtype='u1')
    labels[closer >= .999] = 5
    labels[match > 1e-6] = 4
    labels[match >= .5] = 3
    labels[support < .5] = 2
    labels[outside] = 1
    labels[~valid] = 0
    return labels


def self_test():
    def parameters(tx=0, border=0, flip=0):
        transform = np.eye(4)
        transform[0, 3] = tx
        return struct.pack('<24fII6f8I', *transform.ravel(), -1, 1, 1, -1,
                           -1, 1, 1, -1, 16, 12, 1, 100, flip, 0,
                           100/99, 100/99, 0, 1, border, 0, 16, 12, 0, 0)
    source = np.full((12, 16), .5, dtype='f4')
    assert np.all(classify(source, source, parameters()) == 3)
    assert np.all(classify(source, source, parameters(flip=1)) == 3)
    assert np.all(classify(source, source*.5, parameters()) == 5)
    assert np.all(classify(source, source+.25, parameters()) == 6)
    assert np.all(classify(np.ones_like(source), source, parameters()) == 5)
    assert np.all(classify(np.ones_like(source), np.ones_like(source), parameters(tx=100)) == 3)
    assert np.all(classify(source, source, parameters(tx=100)) == 1)
    guarded = classify(source, source, parameters(border=2))
    assert np.all(guarded[2:-2, 2:-2] == 3) and np.all(guarded[:, :2] == 2)
    chunked = np.concatenate([classify(source[:6], source, parameters(), 0),
                              classify(source[6:], source, parameters(), 6)])
    assert np.array_equal(chunked, classify(source, source, parameters()))


def audit(inputs, replay, output):
    self_test()
    output.mkdir(parents=True, exist_ok=False)
    rows = []
    for name in (inputs/'gpu-inputs/cases.txt').read_text().splitlines():
        gpu, cpu = inputs/'gpu-inputs'/name, inputs/'cpu-reference'/name
        native = texture(cpu/'target-depth.afw', (41,))[:, :, 0]
        source = texture(gpu/'source-depth.afw', (41,))[:, :, 0]
        color = texture(replay/name/'finished-color.afw', (28,))
        params = (gpu/'source-canvas-params.bin').read_bytes()
        classes = np.concatenate([classify(native[y:y+128], source, params, y)
                                  for y in range(0, native.shape[0], 128)])
        metadata = json.loads((cpu/'metadata.json').read_text())
        n, f = metadata['sourceDepthNear'], metadata['sourceDepthFar']
        distance = n*f/(f-native.astype('f8')*(f-n))
        unknown = color[:, :, 3] == 0
        close = (native < 1) & (distance < metadata['unitsPerMetre']*2)
        counts = lambda region: {label: int(((classes == i) & region).sum()) for i, label in enumerate(LABELS)}
        row = dict(name=name, pixels=int(native.size), all=counts(np.ones_like(unknown)),
                   unknown=counts(unknown), unknownPixels=int(unknown.sum()),
                   nearGeometry=counts(close), nearGeometryPixels=int(close.sum()),
                   unknownNearGeometry=counts(unknown & close))
        rows.append(row)
        picture = np.array(color[:, :, :3])//3
        picture[unknown] = PALETTE[classes[unknown]]
        Image.fromarray(picture).resize((1000, 1000)).save(output/(name+'.png'))
        print(name, json.dumps(row['unknown']))
    result = dict(schema=96, cases=rows, labels=dict(zip(LABELS, PALETTE.tolist())),
                  nativeDataUse='CPU-only attribution after source-only GPU replay',
                  interpretation='Approximate visibility, not ownership or color correctness. No semantic hand mask. At least half of the bilinear footprint must have matching depth to classify visible_surface.')
    (output/'visibility.json').write_text(json.dumps(result, indent=2)+'\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inputs', type=Path)
    parser.add_argument('replay', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    audit(args.inputs, args.replay, args.output)
