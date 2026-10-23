"""Audit v11 cropped stage contracts and diagnose possible color/geometry age mismatch.

All checks stay within each recorded crop. Nothing is reconstructed outside it.
The retained target is intended to contain current hand shading and skipped/stale
world color; it is never a native-world goal. Stage invariants do not prove quality.
The claimed current hand shading also needs independent provenance: unchanged
historical hand RGB despite changing geometry is suspicious, not proof of failure.
"""
import argparse
import json
import re
import struct
from pathlib import Path

import numpy as np

from afw_material_oracle_audit import decode as decode_common

PLANES = {
    "history-color", "history-depth", "history-mask", "target-color", "target-depth",
    "target-mask", "target-motion", "other-color", "other-depth", "other-mask",
    "after-history", "after-stereo", "after-native-hands", "output-motion", "output-depth",
}
HEADER = struct.Struct("<8s7I")
BPP = {2: 16, 10: 8, 16: 8, 26: 4, 28: 4, 29: 4, 34: 4, 41: 4, 42: 4,
       54: 2, 57: 2, 61: 1, 62: 1, 87: 4, 91: 4}
NAME = re.compile(r"[A-Za-z0-9_-]{1,80}\Z")


def need(condition, message):
    if not condition:
        raise ValueError(message)


def manifest(path):
    fields, planes, blobs = {}, {}, {}
    need(path.stat().st_size <= 65536, "oversized manifest")
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line:
            continue
        if line.startswith(("plane=", "blob=")):
            parts = line.split()
            kind, name = parts[0].split("=", 1)
            table = planes if kind == "plane" else blobs
            need(NAME.fullmatch(name) and name not in planes and name not in blobs, "invalid/duplicate plane or blob name")
            values = {}
            for part in parts[1:]:
                key, value = part.split("=", 1)
                need(key not in values, "duplicate layout field")
                values[key] = int(value)
            table[name] = values
        else:
            key, value = line.split("=", 1)
            need(key not in fields, "duplicate manifest field")
            fields[key] = value
    need(fields.get("format") == "AFWHandTrail1" and fields.get("status") == "complete"
         and fields.get("error", "") == "" and fields.get("io_error", "0") == "0", "incomplete/failed manifest")
    need(PLANES <= planes.keys() and len(planes) <= 20, "missing required plane or excessive plane count")
    need(len(blobs) <= 16, "excessive blob count")
    return fields, planes, blobs


def decode(raw, width, height, fmt):
    if fmt in (2, 16):
        return np.frombuffer(raw, "<f4").reshape(height, width, 4 if fmt == 2 else 2).astype(float)
    if fmt in (42, 57):
        return np.frombuffer(raw, "<u4" if fmt == 42 else "<u2").reshape(height, width, 1).astype(float)
    if fmt == 61:
        return np.frombuffer(raw, "u1").reshape(height, width, 1).astype(float) / 255
    return decode_common(raw, width, height, fmt)


def load(sample, *, full_eye=False):
    sample = Path(sample)
    fields, layouts, blob_layouts = manifest(sample / "manifest.txt")
    metadata_path = sample / "metadata.txt"
    need(metadata_path.stat().st_size <= 65536, "metadata text oversized")
    metadata = metadata_path.read_text(encoding="utf-8")
    if full_eye:
        need("capture_profile=passive_edges\n" in metadata and "crop=full_eye\n" in metadata,
             "not a full-eye edge capture")
    fw, fh = int(fields["full_width"]), int(fields["full_height"])
    need(0 < fw <= 16384 and 0 < fh <= 16384, "invalid full grid")
    crop, total = None, 0
    for name, layout in layouts.items():
        x, y, w, h = (layout[k] for k in ("x", "y", "width", "height"))
        if full_eye:
            need((x, y, w, h) == (0, 0, fw, fh), "not a complete eye grid")
            sw, sh, ox, oy = (layout[k] for k in ("source_width", "source_height", "origin_x", "origin_y"))
            expected = (2*fw, fh, int(fields["eye"])*fw, 0) if name == "current-ui" else (fw, fh, 0, 0)
            need((sw, sh, ox, oy) == expected, "source eye region mismatch")
        else:
            need(0 < w <= 1280 and 0 < h <= 1280 and 0 <= x <= fw-w and 0 <= y <= fh-h, "invalid crop")
        need(layout["full_width"] == fw and layout["full_height"] == fh, "full grid mismatch")
        current = (x, y, w, h)
        need(crop is None or crop == current, "plane crop/grid/origin mismatch")
        crop = current
        fmt, bpp = layout["format"], layout["bpp"]
        need(fmt in BPP and BPP[fmt] == bpp and layout["row_bytes"] == w*bpp
             and layout["mapped_row_pitch"] >= w*bpp, "invalid format or row pitch")
        expected = w*h*bpp
        need((sample / (name + ".afw")).stat().st_size == HEADER.size + expected, "plane file size mismatch")
        total += expected
    blobs = {}
    for name, layout in blob_layouts.items():
        size = layout["bytes"]
        need(0 < size <= 65536, "blob size invalid")
        path = sample / (name + ".bin")
        need(path.stat().st_size == size, "blob file size mismatch")
        total += size
        blobs[name] = path.read_bytes()
    total += metadata_path.stat().st_size
    need(total == int(fields["payload_bytes"]) and total <= (512 if full_eye else 128)*1024**2, "payload budget/total mismatch")
    need("runtime=native_hands_v11" in metadata and "NOT_full_native_goal" in metadata, "not a v11 provenance capture")
    need(len(blobs.get("frame-facts", b"")) == 72, "missing/invalid frame facts")
    version, history_gen, target_gen, history_eye, target_eye, other_eye, history_first, history_time, target_time = struct.unpack("<9Q", blobs["frame-facts"])
    need(version == 1 and target_gen > 0 and target_gen == history_gen + 1
         and target_gen == int(fields["generation"]), "generation/frame facts mismatch")
    need(target_eye in (0, 1) and target_eye == history_eye == int(fields["eye"])
         and other_eye == 1-target_eye and history_first == 1, "eye/history-first frame facts mismatch")
    for flag in ("pipeline-complete", "stereo-dispatched"):
        need(blobs.get(flag) == struct.pack("<I", 1), "missing or false " + flag)
    arrays = {}
    for name, layout in layouts.items():
        raw = (sample / (name + ".afw")).read_bytes()
        magic, version, size, w, h, fmt, bpp, row = HEADER.unpack_from(raw)
        need(magic == b"AFWTEX1\0" and version == 1 and size == 36
             and (w, h, fmt, bpp, row) == tuple(layout[k] for k in ("width", "height", "format", "bpp", "row_bytes")), "AFWTEX1 header/layout mismatch")
        arrays[name] = decode(raw[size:], w, h, fmt)
    for name in ("history-mask", "target-mask", "other-mask"):
        need(layouts[name]["format"] == 62 and np.isin(arrays[name], [0, 255]).all(), "mask is not an exact 0/255 R8_UINT bitmask")
    for name in ("history-depth", "target-depth", "other-depth", "output-depth"):
        need(arrays[name].shape[-1] == 1, "depth channel mismatch")
    for name in ("target-motion", "output-motion"):
        need(arrays[name].shape[-1] == 2, "motion channel mismatch")
    for name in ("after-history", "after-stereo", "after-native-hands"):
        need(arrays[name].shape[-1] == 4 and layouts[name]["format"] == 28, "v11 stage must be RGBA8_UNORM")
        need(np.isin(arrays[name][..., 3], [0, 1]).all(), "invalid stage ownership alpha")
    return fields, layouts, arrays, crop


def quantize(values, fmt):
    """Expected storage conversion, not an image-quality tolerance."""
    if fmt in (28, 87):
        return np.rint(np.clip(values, 0, 1) * 255) / 255
    if fmt in (10, 34, 54):
        return values.astype("<f2").astype(float)
    if fmt in (2, 16, 41):
        return values.astype("<f4").astype(float)
    raise ValueError("unsupported exact tuple output conversion")


def color_geometry_provenance(p, layouts):
    """Observations only: exact copies can pass with an already-stale input.

    Identical RGB is legitimate for stationary content, and changed RGB does not
    prove that it belongs to the current geometry. Flag a narrower conjunction:
    historical hand RGB all unchanged, changed hand coverage, and changed depth
    in the union of the two masks. This is not a native reference or color-based
    hand detector and must not change the stage-contract pass/CLI exit status.
    """
    hm, tm = (p[name + "-mask"][..., 0] == 255 for name in ("history", "target"))
    union = hm | tm
    equal_rgb = (p["history-color"][..., :3] == p["target-color"][..., :3]).all(-1)
    hd, td = (p[name + "-depth"][..., 0] for name in ("history", "target"))
    depth_valid = np.isfinite(hd) & np.isfinite(td) & (hd >= 0) & (hd <= 1) & (td >= 0) & (td <= 1)
    depth_equal = hd == td
    # Diagnostic raw-D24 precision floor, not a view-distance agreement test.
    depth_changed = depth_valid & (np.abs(hd - td) > 2.0 / 16777215.0)

    def observations(region):
        n = int(region.sum())
        valid = region & depth_valid
        valid_n = int(valid.sum())
        return {
            "pixels": n,
            "exact_rgb_pixels": int((region & equal_rgb).sum()),
            "exact_rgb_fraction": float(equal_rgb[region].mean()) if n else None,
            "valid_depth_pair_pixels": valid_n,
            "exact_depth_pixels": int((valid & depth_equal).sum()),
            "exact_depth_fraction": float(depth_equal[valid].mean()) if valid_n else None,
            "depth_changed_above_two_d24_steps_pixels": int((region & depth_changed).sum()),
        }

    scopes = {"entire_crop": np.ones(hm.shape, bool), "history_hand": hm,
              "target_hand": tm, "hand_union": union,
              "history_hand_only": hm & ~tm, "target_hand_only": tm & ~hm}
    observations_by_scope = {name: observations(region) for name, region in scopes.items()}
    changed_coverage = int((hm ^ tm).sum())
    union_n = int(union.sum())
    formats_match = layouts["history-color"]["format"] == layouts["target-color"]["format"]
    suspicious = bool(formats_match and hm.any() and tm.any() and changed_coverage
                      and equal_rgb[hm].all() and (union & depth_changed).any())
    if suspicious:
        status = "suspicious_unchanged_hand_color_despite_changed_geometry"
    elif not hm.any() or not tm.any():
        status = "freshness_unknown_missing_hand_coverage"
    elif not changed_coverage and equal_rgb[union].all():
        status = "freshness_unknown_static_compatible"
    else:
        status = "freshness_unknown_no_stale_color_signature"
    return {
        "status": status, "suspicious": suspicious, "freshness_proven": False,
        "affects_stage_invariants_pass": False,
        "rgb_comparison": "exact_decoded_rgb_same_pixel_no_reprojection",
        "color_storage_formats_match": formats_match,
        "mask_symmetric_difference_pixels": changed_coverage,
        "mask_intersection_over_union": float((hm & tm).sum() / union_n) if union_n else None,
        "depth_difference_floor_raw": 2.0 / 16777215.0,
        "scopes": observations_by_scope,
    }


def audit(sample):
    fields, layouts, p, crop = load(sample)
    mask = p["target-mask"][..., 0] == 255
    target, depth, motion = p["target-color"], p["target-depth"], p["target-motion"]
    need(target.shape[-1] in (3, 4), "target color channel mismatch")
    native_valid = (mask & np.isfinite(target).all(-1) & np.isfinite(depth).all(-1)
                    & np.isfinite(motion).all(-1) & (depth[..., 0] >= 0) & (depth[..., 0] < 1))
    # Current v11 cached target is UNORM, not sRGB. Do not silently compare raw
    # sRGB bytes to shader-linear output if a future capture changes that ABI.
    need(layouts["target-color"]["format"] not in (29, 91), "sRGB target requires explicit shader-linear tuple audit")
    final, history, stereo = p["after-native-hands"], p["after-history"], p["after-stereo"]
    color_expected = quantize(target[..., :3], layouts["after-native-hands"]["format"])
    depth_expected = quantize(depth, layouts["output-depth"]["format"])
    motion_expected = quantize(motion, layouts["output-motion"]["format"])
    native_bad = native_valid & ((final[..., :3] != color_expected).any(-1)
                                 | (p["output-depth"] != depth_expected).any(-1)
                                 | (p["output-motion"] != motion_expected).any(-1) | (final[..., 3] != 1))
    valid_history = (history[..., 3] > .5) & ~mask
    valid_stereo = (stereo[..., 3] > .5) & ~mask
    overwritten_history = valid_history & ((history[..., :3] != stereo[..., :3]).any(-1) | (stereo[..., 3] <= .5))
    overwritten_stereo = valid_stereo & ((stereo[..., :3] != final[..., :3]).any(-1) | (final[..., 3] <= .5))
    report = {
        "sample": str(Path(sample).resolve()), "eye": int(fields["eye"]), "generation": int(fields["generation"]),
        "crop_xywh": list(crop), "outside_crop": "unknown_not_analyzed", "native_world_goal": False,
        "quality_scored": False, "automatic_colored_hand_detection": False,
        "target_role": "retained_current_hand_shading_and_skipped_world_NOT_native_world",
        "current_mask_pixels": int(mask.sum()), "native_valid_tuple_pixels": int(native_valid.sum()),
        "native_invalid_input_pixels": int((mask & ~native_valid).sum()),
        "native_tuple_mismatch_pixels": int(native_bad.sum()),
        "accepted_history_overwritten_by_stereo_pixels": int(overwritten_history.sum()),
        "accepted_stereo_overwritten_by_final_pixels": int(overwritten_stereo.sum()),
        "accepted_outside_mask_after_history": int(valid_history.sum()),
        "accepted_outside_mask_after_stereo": int(valid_stereo.sum()),
        "accepted_outside_mask_after_final": int(((final[..., 3] > .5) & ~mask).sum()),
        "stereo_newly_accepted_world_pixels": int((~valid_history & valid_stereo).sum()),
        "final_newly_accepted_world_pixels": int((~valid_stereo & (final[..., 3] > .5) & ~mask).sum()),
    }
    report["stage_invariants_pass"] = not (native_bad.any() or overwritten_history.any() or overwritten_stereo.any())
    report["color_geometry_provenance"] = color_geometry_provenance(p, layouts)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, help="HandTrail root or one sample directory")
    parser.add_argument("--output", type=Path, help="Optional JSON report file")
    args = parser.parse_args()
    samples = [args.capture] if (args.capture / "manifest.txt").exists() else sorted(args.capture.glob("sample-*-eye-*"))
    need(samples, "no sample directories")
    reports = [audit(sample) for sample in samples]
    text = json.dumps({"native_world_goal": False, "samples": reports}, indent=2)
    if args.output:
        args.output.write_text(text + "\n", encoding="utf-8")
    print(text)
    return 0 if all(r["stage_invariants_pass"] for r in reports) else 2


if __name__ == "__main__":
    raise SystemExit(main())
