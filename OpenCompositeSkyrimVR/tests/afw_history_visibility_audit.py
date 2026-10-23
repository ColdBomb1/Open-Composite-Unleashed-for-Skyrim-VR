"""Classify the offline history protection experiment. Native is scoring-only."""
import json
import sys
from pathlib import Path

import numpy as np
from afw_quality_metrics import load
from afw_semantic_composite_audit import dilate_square


def audit(capture, root):
    reports = []
    for i in range(8):
        name = f'frame-{i:03d}'
        frame, out = capture/name, root/name
        c = np.fromfile(frame/'stereo_world_constants.bin', dtype='<f4')
        surface = load(out/'validate_player/base_surface.afwtex')
        h, w = surface.shape[:2]
        native = load(frame/'native_target_color.afwtex')[..., :3].astype(np.float32)
        native_mask = load(frame/'native_target_first_person_mask.afwtex')[..., 0] != 0
        band = dilate_square(native_mask) & ~native_mask
        baseline = load(out/'baseline/color.afwtex')[..., :3].astype(np.float32)
        candidate = load(out/'validate_player/color.afwtex')[..., :3].astype(np.float32)
        error_delta = (abs(candidate-native)-abs(baseline-native)).mean(axis=2)
        changed = np.any(candidate != baseline, axis=2)
        ys, xs = np.mgrid[:h, :w].astype(np.float32)
        depth = c[18]*c[19]/(c[19]-surface[..., 2]*(c[19]-c[18]))*c[28]
        target = np.stack(((c[20]+(xs+.5)/w*(c[21]-c[20]))*depth,
                           (c[22]+(ys+.5)/h*(c[23]-c[22]))*depth, -depth), axis=2)
        pose = c[:16].reshape(4, 4)
        source = (target-pose[:3, 3]) @ pose[:3, :3]
        expected = -source[..., 2]
        uv = np.stack(((source[..., 0]/expected-c[24])/(c[25]-c[24]),
                       (source[..., 1]/expected-c[26])/(c[27]-c[26])), axis=2)
        oob = np.any((uv < 0) | (uv >= 1), axis=2) | (expected <= .001)
        texture_uv = uv*(1-2*c[34:36])+c[34:36]
        px = np.clip((texture_uv[..., 0]*c[32]).astype(np.int32), 0, int(c[32])-1)
        py = np.clip((texture_uv[..., 1]*c[33]).astype(np.int32), 0, int(c[33])-1)
        observed = load(frame/'current_other_eye_depth.afwtex')[py, px, 0]
        observed = c[18]*c[19]/(c[19]-observed*(c[19]-c[18]))*c[28]
        mask = load(frame/'current_other_eye_first_person_mask.afwtex')[py, px, 0] != 0
        occluded = ~oob & (observed < expected*.95)
        supported = ~oob & mask & (abs(observed-expected) <= expected*.05)
        report = dict(frame=name)
        report['player_motion_pixels'] = {}
        for role in ('source', 'current_other_eye', 'native_target'):
            player = load(frame/f'{role}_first_person_mask.afwtex')[..., 0] != 0
            motion = load(frame/f'{role}_motion_vectors.afwtex').astype(np.float32)
            motion *= np.array([w, h], dtype=np.float32)
            report['player_motion_pixels'][role] = np.percentile(
                motion[player], [10, 50, 90], axis=0).tolist() if player.any() else None
        if (out/'coherent/depth.afwtex').exists():
            native_depth = load(frame/'native_target_depth.afwtex')[..., 0]
            owner = load(out/'coherent/ownership.afwtex')[..., 0]
            body = (owner & 8) != 0
            world = ((owner & 2) != 0) & ~body
            report['depth_test'] = {}
            for variant in ('unknown_only', 'coherent'):
                err = abs(load(out/variant/'depth.afwtex')[..., 0] - native_depth)
                report['depth_test'][variant] = {
                    label: dict(mae=float(err[region].mean()),
                                fraction_over_001=float((err[region] > .001).mean()))
                    for label, region in [('body', body), ('world', world)] if region.any()}
            before = load(out/'unknown_only/color.afwtex')[..., :3].astype(np.float32)
            after = load(out/'coherent/color.afwtex')[..., :3].astype(np.float32)
            report['depth_test']['color_variation'] = float(abs(before-after).mean())
            report['depth_test']['motion_unchanged'] = bool(np.array_equal(
                load(out/'unknown_only/motion.afwtex'), load(out/'coherent/motion.afwtex')))
        for label, region in [('oob', oob), ('occluded_player', occluded & mask),
                              ('occluded_world', occluded & ~mask), ('supported', supported),
                              ('rejected', ~(oob | occluded | supported))]:
            affected = changed & region
            report[label] = dict(changed=int(affected.sum()),
                outside=int((affected & ~native_mask).sum()),
                band=int((affected & band).sum()),
                error_delta_sum=float(error_delta[affected].sum()),
                band_error_delta_sum=float(error_delta[affected & band].sum()))
        reports.append(report)
    (root/'history-visibility-audit.json').write_text(json.dumps(reports, indent=2))
    print(json.dumps(reports, indent=2))


if __name__ == '__main__':
    audit(*map(Path, sys.argv[1:3]))
