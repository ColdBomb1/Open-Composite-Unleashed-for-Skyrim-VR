"""Offline ORACLE-depth stereo material gather; not the deployed temporal AFW warp.

Target native depth is a diagnostic input. Target color/materials ONLY score
results. No forward splat, hole fill, target-color fallback, clamped eye/crop
coordinates, or temporal MV copying. Missing crop data is not a disocclusion.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from afw_material_oracle_audit import load, decode, camera_report


def normalize(x):
    return x / np.maximum(np.linalg.norm(x, axis=-1, keepdims=True), 1e-30)


def decode_normal(encoded):
    f = encoded[..., :2] * 2 - 1
    n = np.concatenate((f, (1 - np.abs(f).sum(axis=-1))[..., None]), axis=-1)
    t = np.clip(-n[..., 2:3], 0, 1)
    n[..., :2] += np.where(n[..., :2] >= 0, -t, t)
    return -normalize(n)


def encode_normal(normal):
    n = -normalize(normal)
    n /= np.abs(n).sum(axis=-1, keepdims=True)
    wrapped = (1 - np.abs(n[..., [1, 0]])) * np.where(n[..., :2] >= 0, 1, -1)
    return np.where(n[..., 2:3] >= 0, n[..., :2], wrapped) * .5 + .5


def unproject(uv, depth, inverse):
    clip = np.concatenate((uv * [2, -2] + [-1, 1], depth[..., None],
                           np.ones_like(depth[..., None])), axis=-1)
    h = clip @ inverse.T  # installed shader mul(row_major matrix, column vector)
    return h[..., :3] / h[..., 3:4]


def project(points, matrix):
    h = np.concatenate((points, np.ones_like(points[..., :1])), axis=-1) @ matrix.T
    with np.errstate(divide="ignore", invalid="ignore"):
        ndc = h[..., :3] / h[..., 3:4]
    return ndc[..., :2] * [.5, -.5] + .5, ndc[..., 2], h[..., 3]


def camera_constants(meta, planes):
    report = camera_report(meta, planes)
    if max(x["vp_inverse_max_residual"] for x in report["eyes"]) > 1e-4:
        raise ValueError("Unverified camera inverses")
    if not np.allclose(report["dynamic_resolution_params2"], 1):
        raise ValueError("This offline experiment only supports the captured full-resolution grid")
    first = int(meta["cs-b12_range"].split(",")[0])
    cb = np.frombuffer(planes["cs-b12"], "<f4", 87*4, first*16).reshape(87, 4).astype(float)
    return cb


def scalar_stats(values):
    a = np.asarray(values)
    a = a[np.isfinite(a)]
    return {"count": int(a.size), "mean": float(a.mean()) if a.size else None,
            "p50_p90_p99_max": np.percentile(a, [50, 90, 99, 100]).tolist() if a.size else []}


def pixel_grid(rect, eye_size, eye):
    x0, y0, x1, y1 = rect
    w, h = eye_size
    y, x = np.mgrid[y0:y1, x0:x1]
    return np.stack(((x + .5 - eye*w) / w, (y + .5) / h), axis=-1)


def correspondence(target_uv, target_depth, source_full_depth, cb, eye_size,
                   target_eye, origin_scale=1):
    """Backward lookup; quantization-aware reciprocal test is done per gather tap."""
    source_eye = 1 - target_eye
    target_inv = cb[64+target_eye*4:68+target_eye*4]
    source_vp = cb[16+source_eye*4:20+source_eye*4]
    source_inv = cb[64+source_eye*4:68+source_eye*4]
    target_vp = cb[16+target_eye*4:20+target_eye*4]
    target_pos = unproject(target_uv, target_depth, target_inv)
    delta = origin_scale * (cb[80+target_eye, :3] - cb[80+source_eye, :3])
    source_pos = target_pos + delta
    source_uv, source_z, source_w = project(source_pos, source_vp)
    visible = (np.isfinite(source_uv).all(axis=-1) & np.isfinite(source_z) &
               (source_w > 0) & (source_z >= 0) & (source_z < 1) &
               (target_depth >= 0) & (target_depth < 1) &
               (source_uv >= 0).all(axis=-1) & (source_uv < 1).all(axis=-1))
    w, h = eye_size
    xy = source_uv * [w, h] - .5
    # Safe indices are only for memory access. Validity NEVER uses clamped UV.
    safe_xy = np.nan_to_num(xy, nan=-1, posinf=-1, neginf=-1)
    nearest = np.floor(safe_xy + .5).astype(np.int64)
    x = np.clip(nearest[..., 0], 0, w-1)
    y = np.clip(nearest[..., 1], 0, h-1)
    observed = source_full_depth[y, x]
    # View distance rather than arbitrary raw nonlinear depth tolerance.
    sampled_pos = unproject((np.stack((x, y), -1) + .5) / [w, h], observed, source_inv)
    source_view = cb[source_eye*4:source_eye*4+4]
    expected_distance = np.abs(source_pos @ source_view[2, :3] + source_view[2, 3])
    observed_distance = np.abs(sampled_pos @ source_view[2, :3] + source_view[2, 3])
    relative = (observed_distance - expected_distance) / np.maximum(expected_distance, 1e-9)
    back_uv, _, back_w = project(sampled_pos - delta, target_vp)
    reciprocal = np.linalg.norm((back_uv - target_uv) * [w, h], axis=-1)
    return {"xy": xy, "in_eye": visible, "depth_relative": relative,
            "reciprocal_px": reciprocal, "source_z": source_z,
            "expected_distance": expected_distance, "back_w": back_w}


def gather(source, source_depth, mapping, source_rect, eye_size, source_eye, cb,
           target_uv, target_eye, origin_scale=1, tolerance=.01):
    """Four bilinear taps, rejected independently by view-depth and reciprocity.

    Normals are decoded/basis-converted BEFORE this function, never averaged
    as wrapped octahedral coordinates. No output is returned without support.
    """
    w, h = eye_size
    rect = np.array(source_rect)
    offset = rect[:2] - [source_eye*w, 0]
    xy = mapping["xy"] - offset
    base = np.floor(np.nan_to_num(xy, nan=-1, posinf=-1, neginf=-1)).astype(np.int64)
    frac = xy - base
    out = np.zeros((*xy.shape[:2], source.shape[-1]), dtype=float)
    weights = np.zeros(xy.shape[:2], dtype=float)
    source_inv = cb[64+source_eye*4:68+source_eye*4]
    target_vp = cb[16+target_eye*4:20+target_eye*4]
    source_view = cb[source_eye*4:source_eye*4+4]
    delta = origin_scale * (cb[80+target_eye, :3] - cb[80+source_eye, :3])
    for dx, dy in ((0, 0), (1, 0), (0, 1), (1, 1)):
        index = base + [dx, dy]
        valid = mapping["in_eye"] & (index >= 0).all(axis=-1) & (index < source.shape[1::-1]).all(axis=-1)
        x = np.clip(index[..., 0], 0, source.shape[1]-1)
        y = np.clip(index[..., 1], 0, source.shape[0]-1)
        depth = source_depth[y, x]
        pos = unproject((index + offset + .5) / [w, h], depth, source_inv)
        distance = np.abs(pos @ source_view[2, :3] + source_view[2, 3])
        expected = mapping["expected_distance"]
        relative = np.abs(distance - expected) / np.maximum(expected, 1e-9)
        back_uv, _, back_w = project(pos - delta, target_vp)
        reciprocal = np.linalg.norm((back_uv - target_uv) * [w, h], axis=-1)
        valid &= (depth >= 0) & (depth < 1) & (back_w > 0) & (relative <= tolerance) & (reciprocal <= 1.5)
        weight = np.where(valid, (frac[..., 0] if dx else 1-frac[..., 0]) *
                                (frac[..., 1] if dy else 1-frac[..., 1]), 0)
        # A corrupt material sample must not contaminate a valid neighbor.
        weight = np.where(np.isfinite(source[y, x]).all(axis=-1), weight, 0)
        out += np.nan_to_num(source[y, x]) * weight[..., None]
        weights += weight
    out /= np.maximum(weights[..., None], 1e-30)
    return out, weights


def render_card(output, name, target, reconstructed, valid, native_albedo, gathered_albedo):
    card = Image.new("RGB", (1536, 1100), (20, 20, 20))
    draw = ImageDraw.Draw(card)
    draw.text((12, 8), "ORACLE DEPTH cross-eye diagnostic, NOT temporal AFW / magenta = unavailable or rejected", fill="white")
    error = np.clip(np.abs(reconstructed - target) * 8, 0, 1)
    panels = (target, reconstructed, error, native_albedo, gathered_albedo, np.repeat(valid[..., None], 3, -1).astype(float))
    labels = ("Native submitted reference", "Other-eye color gather / no fill", "Absolute RGB error x8 / supported pixels",
              "Native raw albedo", "Other-eye raw albedo gather", "Valid source support (white)")
    for i, (a, label) in enumerate(zip(panels, labels)):
        rgb = np.nan_to_num(a[..., :3]).copy()
        if i in (1, 2, 4):
            rgb[~valid] = [.35, 0, .35]
        img = Image.fromarray(np.round(np.clip(rgb, 0, 1) * 255).astype(np.uint8))
        img.thumbnail((508, 508))
        x, y = i % 3 * 512, 35 + i // 3 * 535
        draw.text((x+8, y), label, fill="white")
        card.paste(img, (x, y+20))
    card.save(output / name)


def analyze(path, output, tolerances):
    meta, raw, layout = load(path)
    cb = camera_constants(meta, raw)
    eye_size = tuple(map(int, meta["eye_dimensions"].split(",")))
    arrays = {name: decode(value, *layout[name][:3]) for name, value in raw.items() if not name.startswith("cs-")}
    full_depth = arrays["main-depth"][..., 0]
    w, h = eye_size
    if full_depth.shape != (h, w*2):
        raise ValueError("Main depth grid mismatch")
    item = {"sequence": int(meta["sequence"]), "eyes": [],
            "nonfinite": {k: int((~np.isfinite(a)).sum()) for k, a in arrays.items()}}
    for eye in (0, 1):
        other = 1-eye
        rect = tuple(map(int, meta[f"eye{eye}-mrt3_rect"].split(",")))
        source_rect = tuple(map(int, meta[f"eye{other}-mrt3_rect"].split(",")))
        uv = pixel_grid(rect, eye_size, eye)
        x0, y0, x1, y1 = rect
        sx0, sy0, sx1, sy1 = source_rect
        depth = full_depth[y0:y1, x0:x1]
        source_depth = full_depth[sy0:sy1, sx0:sx1]
        source_full = full_depth[:, other*w:(other+1)*w]
        target_color = arrays[f"eye{eye}-submitted"][..., :3]
        source_color = arrays[f"eye{other}-submitted"][..., :3]
        if int(meta[f"eye{eye}_submit_flags"]) & 1:
            target_color = target_color[::-1]
        if int(meta[f"eye{other}_submit_flags"]) & 1:
            source_color = source_color[::-1]
        target_albedo = arrays[f"eye{eye}-mrt3"][..., :3]
        source_albedo = arrays[f"eye{other}-mrt3"][..., :3]
        target_normal = decode_normal(arrays[f"eye{eye}-mrt2"])
        source_normal = decode_normal(arrays[f"eye{other}-mrt2"])
        # Rotation-only view-space -> world-space -> target-view-space.
        basis = cb[eye*4:eye*4+3, :3] @ cb[56+other*4:59+other*4, :3]
        transformed_normal = normalize(source_normal @ basis.T)
        sss = arrays[f"eye{eye}-mrt6"][..., 0] > 1e-5
        native_final_depth = arrays[f"eye{eye}-submitted-depth"][..., 0]
        mv = arrays[f"eye{eye}-mrt1"]
        final_mv = arrays[f"eye{eye}-submitted-motion"]
        eye_report = {"eye": eye, "pixel_count": int(depth.size), "sss_pixels_not_player_identity": int(sss.sum()),
                      "view_basis_max_delta_from_identity": float(np.abs(basis-np.eye(3)).max()),
                      "material_to_submit_depth_absolute": scalar_stats(np.abs(depth-native_final_depth)),
                      "material_to_submit_mv_changed_pixels": int(np.any(mv != final_mv, axis=-1).sum()),
                      "controls": []}
        fixed_scores = []
        # All controls are scored, not automatically selected or fit to target.
        for origin_scale in (1, 0, -1):
            mapping = correspondence(uv, depth, source_full, cb, eye_size, eye, origin_scale)
            local_xy = mapping["xy"] - (np.array(source_rect[:2]) - [other*w, 0])
            in_crop = mapping["in_eye"] & (local_xy >= 0).all(axis=-1) & (local_xy <= [sx1-sx0-1, sy1-sy0-1]).all(axis=-1)
            control = {"origin_scale": origin_scale, "outside_source_eye_pixels": int((~mapping["in_eye"]).sum()),
                       "inside_eye_but_outside_captured_crop": int((mapping["in_eye"] & ~in_crop).sum()),
                       "nearest_relative_depth_error": scalar_stats(np.abs(mapping["depth_relative"][in_crop])),
                       "nearest_reciprocal_error_px": scalar_stats(mapping["reciprocal_px"][in_crop]), "thresholds": []}
            if origin_scale == 1:
                control["sss_coverage_categories_not_player_identity"] = {
                    "outside_eye": int((sss & ~mapping["in_eye"]).sum()),
                    "inside_eye_but_outside_material_crop": int((sss & mapping["in_eye"] & ~in_crop).sum()),
                    "inside_material_crop": int((sss & in_crop).sum())}
            for tolerance in tolerances if origin_scale == 1 else [.01]:
                packed = np.concatenate((source_color, source_albedo, transformed_normal, source_normal), -1)
                gathered, weights = gather(packed, source_depth, mapping, source_rect, eye_size,
                                           other, cb, uv, eye, origin_scale, tolerance)
                valid = weights > 1e-5
                color, albedo = gathered[..., :3], gathered[..., 3:6]
                normal = normalize(gathered[..., 6:9])
                copied_normal = normalize(gathered[..., 9:12])
                err = np.abs(color-target_color).mean(axis=-1)*255
                alb_err = np.abs(albedo-target_albedo).mean(axis=-1)*255
                normal_err = np.degrees(np.arccos(np.clip((normal*target_normal).sum(axis=-1), -1, 1)))
                copied_err = np.degrees(np.arccos(np.clip((copied_normal*target_normal).sum(axis=-1), -1, 1)))
                scores = {"relative_depth_tolerance": tolerance, "valid_pixels": int(valid.sum()), "regions": {}}
                for name, region in (("all", np.ones_like(valid)), ("sss_material_not_player_mask", sss), ("non_sss", ~sss)):
                    keep = valid & region
                    scores["regions"][name] = {"native_pixels": int(region.sum()), "covered_pixels": int(keep.sum()),
                        "rgb_mae_255": scalar_stats(err[keep]), "albedo_mae_255": scalar_stats(alb_err[keep]),
                        "normal_error_degrees": scalar_stats(normal_err[keep]), "unconverted_normal_error_degrees": scalar_stats(copied_err[keep])}
                control["thresholds"].append(scores)
                if tolerance == .01:
                    fixed_scores.append((origin_scale, valid, err, alb_err))
                if origin_scale == 1 and tolerance == .01:
                    render_card(output, f"{path.stem}-eye{eye}-oracle-stereo.png", target_color, color, valid, target_albedo, albedo)
            eye_report["controls"].append(control)
        # Different controls reject different pixels. Compare their strict
        # intersection as well as independent coverage to avoid cherry-picking.
        common = np.logical_and.reduce([entry[1] for entry in fixed_scores])
        eye_report["common_valid_origin_controls"] = [
            {"origin_scale": scale, "pixels": int(common.sum()),
             "rgb_mae_255": scalar_stats(rgb[common]), "albedo_mae_255": scalar_stats(albedo[common])}
            for scale, _, rgb, albedo in fixed_scores]
        item["eyes"].append(eye_report)
    return item


def audit(root, output):
    output.mkdir(parents=True, exist_ok=True)
    result = {"capture": str(root.resolve()), "experiment": "native-target-depth cross-eye gather",
              "production_afw_warp": False, "native_target_color_used_for_output": False,
              "native_target_depth_used_for_output": True, "motion_reconstructed": False,
              "limitations": ["same-time stereo only, not a consecutive temporal capture",
                              "native main depth is an oracle, not proof of retained-depth equality",
                              "material crops do not cover full other-eye view",
                              "SSS mask is not a player ownership mask",
                              "final color and pre-SSS materials are different pipeline stages"],
              "samples": []}
    for path in sorted(root.glob("sample-*.txt")):
        result["samples"].append(analyze(path, output, [.0025, .01, .025]))
    if not result["samples"]:
        raise ValueError("No complete samples")
    (output / "stereo-audit.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    result = audit(args.capture, args.output)
    for sample in result["samples"]:
        for eye in sample["eyes"]:
            control = eye["controls"][0]
            score = control["thresholds"][1]
            print(sample["sequence"], eye["eye"], "valid", score["valid_pixels"], "rgb", score["regions"]["all"]["rgb_mae_255"]["mean"],
                  "albedo", score["regions"]["all"]["albedo_mae_255"]["mean"], "depth", eye["material_to_submit_depth_absolute"])
