"""CPU-only native-reference scoring for current-only V96 source replay.

There are no semantic hand/UI masks. Report near geometry by depth, never label
it as hands, and retain unknown pixels rather than concealing disocclusion.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from audit_afw_source_canvas_capture import texture


def report(inputs, replay, output):
    output.mkdir(parents=True, exist_ok=False)
    manifest = json.loads((inputs/'manifest.json').read_text())
    historical = manifest['temporalHistoryEnabled']
    rows, panels = [], []
    cases = (inputs/'gpu-inputs/cases.txt').read_text().splitlines()
    for name in cases:
        reference = inputs/'cpu-reference'/name
        metadata = json.loads((reference/'metadata.json').read_text())
        color = texture(replay/name/'finished-color.afw', (28,))
        depth = texture(replay/name/'finished-depth.afw', (41,))[:, :, 0]
        native = texture(reference/'target-color.afw', (28,))
        native_depth = texture(reference/'target-depth.afw', (41,))[:, :, 0]
        assert color.shape == native.shape and depth.shape == native_depth.shape
        known = color[:, :, 3] != 0
        near, far = metadata['sourceDepthNear'], metadata['sourceDepthFar']
        infinity = far/(far-near)
        tolerance = 2*np.finfo(np.float32).eps+.01*np.maximum(infinity-native_depth, 0)
        distance = near*far/(far-native_depth.astype('f8')*(far-near))
        rgb = np.abs(color[:, :, :3].astype('i2')-native[:, :, :3])
        h, w = depth.shape
        edge = max(1, int(np.ceil(min(w, h)*.05)))
        interior = np.zeros_like(known)
        interior[edge:-edge, edge:-edge] = True
        valid = np.isfinite(native_depth) & (native_depth >= 0) & (native_depth <= 1)

        def score(region):
            region = region & valid
            count = int(region.sum())
            covered = region & known
            same = covered & (np.abs(depth-native_depth) <= tolerance)
            pct = lambda mask: 100*int((mask & region).sum())/count if count else None
            return dict(pixels=count, unknownPercent=pct(~known),
                        tooNearPercent=pct(known & (depth < native_depth-tolerance)),
                        tooFarPercent=pct(known & (depth > native_depth+tolerance)),
                        knownRGBMAE=float(rgb[covered].mean()) if covered.any() else None,
                        sameDepthRGBMAE=float(rgb[same].mean()) if same.any() else None)

        row = dict(name=name, historyPercent=float(100*np.mean(color[:, :, 3] == 128)) if historical else 0,
                   all=score(np.ones_like(known)), interior=score(interior),
                   peripheralFivePercent=score(~interior),
                   geometryWithinTwoMetres=score((native_depth < 1) & (distance < metadata['unitsPerMetre']*2)),
                   clearDepthSky=score(native_depth == 1))
        mask_path = reference/'target-player-mask.afw'
        if mask_path.exists():
            mask = texture(mask_path, (62,))[:, :, 0] != 0
            row['observedPlayerLighting'] = score(mask)
            row['outsideObservedPlayerLighting'] = score(~mask)
            row['playerMaskScope'] = 'observed-player-lighting; not arbitrary player materials'
        rows.append(row)
        reconstructed = np.array(color[:, :, :3])
        reconstructed[~known] = [255, 0, 255]
        error = np.clip(rgb*5, 0, 255).astype('u1')
        error[~known] = [255, 0, 255]
        panel = Image.new('RGB', (1440, 506), '#181818')
        label = ('world + player-mask history' if manifest['semanticHandMaskAvailable'] else 'unsegmented history diagnostic') if historical else 'current-source reconstruction'
        ImageDraw.Draw(panel).text((8, 6), name+' | native reference | '+label+' (holes magenta) | RGB error x5', fill='white')
        for i, image in enumerate([native[:, :, :3], reconstructed, error]):
            small = Image.fromarray(np.asarray(image)).resize((480, 480), Image.Resampling.LANCZOS)
            panel.paste(small, (i*480, 26))
        panel.save(output/(name+'.png'))
        panels.append(panel)
    sheet = Image.new('RGB', (1440, 506*len(panels)))
    for i, panel in enumerate(panels):
        sheet.paste(panel, (0, i*506))
    sheet.save(output/'comparison.png')
    result = dict(schema=manifest['schema'], cases=rows, targetNativeGPUInputs=0, temporalHistoryEnabled=historical,
                  semanticHandMaskAvailable=manifest['semanticHandMaskAvailable'], worldUISeparated=manifest.get('worldUISeparated', False), performanceRepresentative=False,
                  limitations='Source-only diagnostic. Player masks, when provided, cover observed player LIGHTING only. Depth and RGB differences include visibility, shading and temporal effects. Near-depth region is not a hand mask. No live or performance acceptance.')
    (output/'report.json').write_text(json.dumps(result, indent=2)+'\n')
    for row in rows:
        print(row['name'], json.dumps(row['all']))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inputs', type=Path)
    parser.add_argument('replay', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    report(args.inputs, args.replay, args.output)
