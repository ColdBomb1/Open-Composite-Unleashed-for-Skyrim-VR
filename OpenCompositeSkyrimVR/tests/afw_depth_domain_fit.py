"""Fit observed depth relationships on captured nonhand and hand patches.

These are empirical relationships, not proof of a near plane, viewport range,
material ID, or native-world correctness. Only fully captured four-tap history
footprints participate. Native color is used only for same-pixel mask support.
"""
import argparse
import json
from pathlib import Path

import numpy as np

from afw_hand_trail_audit import load, need
from afw_sky_history_reject_audit import project_depth, stats
from afw_world_stage_audit import capture_contract


def erode(mask, radius=3):
    height, width = mask.shape
    padded = np.pad(mask, radius, constant_values=False)
    result = np.ones(mask.shape, bool)
    for dy in range(2 * radius + 1):
        for dx in range(2 * radius + 1):
            result &= padded[dy:dy+height, dx:dx+width]
    return result


def affine(x, y, mask):
    """OLS plus a bounded residual-trimmed fit; no robust subset called truth."""
    finite = mask & np.isfinite(x) & np.isfinite(y)
    x, y = x[finite], y[finite]
    if len(x) < 16 or np.ptp(x) < 1e-7:
        return {"pixels": len(x), "fit_available": False}

    def fit(keep):
        a, b = x[keep], y[keep]
        mx, my = a.mean(), b.mean()
        variance = np.mean((a - mx) ** 2)
        if variance <= 1e-16:
            return None
        slope = np.mean((a - mx) * (b - my)) / variance
        return float(slope), float(my - slope * mx)

    keep = np.ones(len(x), bool)
    original = fit(keep)
    if original is None:
        return {"pixels": len(x), "fit_available": False}
    model = original
    for _ in range(4):
        residual = y - (model[0] * x + model[1])
        center = np.median(residual)
        mad = np.median(np.abs(residual - center))
        proposed = np.abs(residual - center) <= max(4 * 1.4826 * mad, 2e-6)
        if proposed.sum() < 16 or proposed.sum() < .25 * len(x):
            break
        candidate = fit(proposed)
        if candidate is None:
            break
        keep, model = proposed, candidate

    def summary(coefficients):
        residual = y - (coefficients[0] * x + coefficients[1])
        return {"slope": coefficients[0], "intercept": coefficients[1],
                "rms_all_raw_depth": float(np.sqrt(np.mean(residual ** 2))),
                "absolute_residual_all_raw_depth": stats(np.abs(residual), np.ones(x.shape, bool))}

    ratio_valid = np.abs(1 - x) > 1e-8
    return {"pixels": len(x), "fit_available": True,
            "model": "history_depth = slope * projected_target_depth + intercept",
            "ordinary": summary(original), "trimmed": summary(model),
            "trimmed_fit_pixels": int(keep.sum()),
            "identity_abs_error": stats(np.abs(y - x), np.ones(x.shape, bool)),
            "complement_ratio_history_over_target": stats((1 - y[ratio_valid]) / (1 - x[ratio_valid]), np.ones(int(ratio_valid.sum()), bool))}


def gather_depth(p, constants, crop):
    uv, expected, clip_w = project_depth(p["target-depth"][..., 0], constants, crop, np.float64)
    return gather_at_uv(p, uv, expected, clip_w, crop, constants[16:18])


def gather_at_uv(p, uv, expected, clip_w, crop, fullsize, shift_pixels=(0, 0)):
    x, y, width, height = crop
    coords = uv * fullsize - .5 + shift_pixels
    base = np.floor(coords).astype(np.int64)
    fraction = coords - base
    valid = (np.isfinite(uv).all(-1) & np.isfinite(expected) & np.isfinite(clip_w)
             & (clip_w > 1e-6) & (expected >= 0) & (expected < 1)
             & (base[..., 0] >= x) & (base[..., 0] + 1 < x + width)
             & (base[..., 1] >= y) & (base[..., 1] + 1 < y + height))
    all_world, all_hand = valid.copy(), valid.copy()
    depth = np.zeros(expected.shape)
    for oy in (0, 1):
        for ox in (0, 1):
            px = np.clip(base[..., 0] + ox - x, 0, width - 1)
            py = np.clip(base[..., 1] + oy - y, 0, height - 1)
            z = p["history-depth"][py, px, 0]
            finite = np.isfinite(z) & (z >= 0) & (z < 1)
            all_world &= finite & (p["history-mask"][py, px, 0] == 0)
            all_hand &= finite & (p["history-mask"][py, px, 0] == 255)
            weight = (fraction[..., 0] if ox else 1 - fraction[..., 0]) * (fraction[..., 1] if oy else 1 - fraction[..., 1])
            depth += z * weight
    return expected, depth, all_world, all_hand


def shift_challenge(p, constants, crop, region):
    """Compare integer history-grid shifts on one identical certified pixel set.

    Each candidate still refits its own affine raw-depth model. This tests a
    bounded translation alternative, not arbitrary rescaling or material IDs.
    """
    x, y, width, height = region
    selected_slice = np.s_[y:y+height, x:x+width]
    uv, expected, w = project_depth(p["target-depth"][..., 0], constants, crop, np.float64)
    uv, expected, w = uv[selected_slice], expected[selected_slice], w[selected_slice]
    common = erode(p["target-mask"][..., 0] == 0)[selected_slice]
    shifts = [(0, 0)] + [(s, 0) for s in (-16, -8, -4, -2, -1, 1, 2, 4, 8, 16)]
    shifts += [(0, s) for s in (-16, -8, -4, -2, -1, 1, 2, 4, 8, 16)]
    candidates = []
    for shift in shifts:
        _, history, valid, _ = gather_at_uv(p, uv, expected, w, crop, constants[16:18], shift)
        common &= valid
        candidates.append((shift, history))
    results = [{"history_shift_pixels_xy": list(shift), "fit": affine(expected, history, common)}
               for shift, history in candidates]
    usable = [r for r in results if r["fit"]["fit_available"]]
    best = min(usable, key=lambda r: r["fit"]["ordinary"]["rms_all_raw_depth"]) if usable else None
    return {"fullgrid_xywh": [x + crop[0], y + crop[1], width, height],
            "identical_valid_world_pixels_all_candidates": int(common.sum()),
            "tests_translation_only_not_arbitrary_grid_remapping": True,
            "best_ordinary_fit_shift_xy": best["history_shift_pixels_xy"] if best else None,
            "candidates": results}


def plane_fit(depth, mask):
    """How close is this patch to an ordinary affine screen-space depth plane?"""
    yy, xx = np.indices(mask.shape)
    selected = mask & np.isfinite(depth)
    if selected.sum() < 16:
        return {"pixels": int(selected.sum()), "fit_available": False}
    a = np.stack((xx[selected], yy[selected], np.ones(int(selected.sum()))), axis=1)
    z = depth[selected]
    coefficients = np.linalg.lstsq(a, z, rcond=None)[0]
    residual = z - a @ coefficients
    return {"pixels": len(z), "fit_available": True,
            "depth_per_crop_pixel_x_y_intercept": coefficients.tolist(),
            "rms_raw_depth": float(np.sqrt(np.mean(residual ** 2))),
            "absolute_residual_raw_depth": stats(np.abs(residual), np.ones(z.shape, bool))}


def native_boundary(p):
    mask = p["target-mask"][..., 0] == 255
    color = np.rint(p["target-color"][..., :3] * 255).astype("u1")
    outside = color[~mask]
    need(outside.size > 0, "no unmasked pixels to identify observed clear color")
    values, counts = np.unique(outside, axis=0, return_counts=True)
    clear = values[np.argmax(counts)]
    z = p["target-depth"][..., 0]
    jumps = []
    rgb_jumps = []
    for a, b in ((np.s_[:-1, :], np.s_[1:, :]), (np.s_[:, :-1], np.s_[:, 1:])):
        edge = mask[a] != mask[b]
        inside = np.where(mask[a], z[a], z[b])[edge]
        outside_depth = np.where(mask[a], z[b], z[a])[edge]
        good = np.isfinite(inside) & np.isfinite(outside_depth)
        jumps.append((outside_depth - inside)[good])
        rgb_jumps.append(np.max(np.abs(color[a].astype(float) - color[b]), axis=-1)[edge] / 255)
    jumps = np.concatenate(jumps)
    rgb_jumps = np.concatenate(rgb_jumps)
    return {"observed_modal_unmasked_rgb8": clear.tolist(),
            "unmasked_exact_modal_rgb_fraction": float(counts.max() / len(outside)),
            "mask_pixels": int(mask.sum()),
            "unmasked_rgb8_channel_min": outside.min(axis=0).tolist(),
            "unmasked_rgb8_channel_max": outside.max(axis=0).tolist(),
            "adjacent_mask_boundary_pairs": len(jumps),
            "boundary_pairs_inside_closer_than_outside": int((jumps > 0).sum()),
            "boundary_pairs_inside_closer_by_more_than_0_001": int((jumps > .001).sum()),
            "boundary_outside_minus_inside_raw_depth": stats(jumps, np.ones(jumps.shape, bool)),
            "boundary_absolute_rgb_linf_jump": stats(rgb_jumps, np.ones(rgb_jumps.shape, bool)),
            "boundary_pairs_rgb_jump_more_than_0_05": int((rgb_jumps > .05).sum()),
            "modal_rgb_is_observed_background_not_semantic_hand_detector": True}


def analyze(sample):
    sample = Path(sample)
    fields, layouts, p, crop = load(sample)
    contract = capture_contract(sample, fields, layouts)
    constants = np.frombuffer((sample / "warp-constants.bin").read_bytes(), "<f4")
    expected, history, all_world, all_hand = gather_depth(p, constants, crop)
    world = erode(p["target-mask"][..., 0] == 0) & all_world
    hand = erode(p["target-mask"][..., 0] == 255) & all_hand
    report = {"sample": str(sample.resolve()), "eye": int(fields["eye"]),
              "crop_xywh": list(crop), "contract": contract,
              "native_world_goal": False, "quality_scored": False,
              "history_sample": "bilinear raw depth, all four taps captured and of one mask class",
              "same_pixel_native_boundary": native_boundary(p),
              "world_projected": affine(expected, history, world),
              "hand_projected": affine(expected, history, hand),
              "world_identity_coordinates": affine(p["target-depth"][..., 0], p["history-depth"][..., 0],
                    world & (p["history-mask"][..., 0] == 0)),
              "patches_are_screen_regions_not_material_ids": True,
              "depth_affine_fit_cannot_alone_distinguish_near_plane_viewport_or_planar_grid_remapping": True,
              "bounded_shift_challenge": shift_challenge(p, constants, crop,
                   (768 if int(fields["eye"]) == 0 else 256, 256, 256, 256)),
              "x_bands": [], "y_bands": [], "patches": []}
    for axis, name in ((1, "x_bands"), (0, "y_bands")):
        for start in range(0, world.shape[axis], 256):
            region = np.zeros(world.shape, bool)
            if axis == 1:
                region[:, start:start+256] = True
            else:
                region[start:start+256, :] = True
            report[name].append({"start_fullgrid": start + crop[0 if axis == 1 else 1],
                                 "extent": min(256, world.shape[axis] - start),
                                 "world": affine(expected, history, world & region)})
    for y in range(0, world.shape[0], 256):
        for x in range(0, world.shape[1], 256):
            region = np.zeros(world.shape, bool)
            region[y:y+256, x:x+256] = True
            selected = world & region
            report["patches"].append({"fullgrid_xywh": [x + crop[0], y + crop[1], 256, 256],
                                      "world": affine(expected, history, selected),
                                      "target_plane": plane_fit(expected, selected),
                                      "history_plane": plane_fit(history, selected)})
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    reports = [analyze(p) for p in sorted(args.capture.glob("sample-*-eye-*")) if p.is_dir()]
    need(reports, "no capture samples")
    text = json.dumps({"samples": reports}, indent=2, allow_nan=False)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(text + "\n", encoding="utf-8")
    print(text)


if __name__ == "__main__":
    main()
