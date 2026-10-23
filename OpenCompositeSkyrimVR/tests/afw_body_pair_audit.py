"""Decode raw BodyPair captures without changing them; preview player coverage.

Depth disagreements are evidence, NOT an automatically validated visibility mask.
The reference is the rendered eye at Submit, not a native goal for the skipped eye.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw


def read_metadata(path):
    result = {}
    for line in path.read_text().splitlines():
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        if key in result and result[key] != value:
            raise ValueError(f"Conflicting metadata: {key}")
        result[key] = value
    if result.get("pair_complete") != "1" or result.get("pair_revision") not in ("1", "2"):
        raise ValueError("Unsupported or incomplete capture")
    return result


def color_preview(path, width, height, fmt, color_space):
    if fmt == 10:  # R16G16B16A16_FLOAT
        rgb = np.fromfile(path, dtype="<f2").reshape(height, width, 4)[..., :3].astype(np.float32)
    elif fmt == 24:  # R10G10B10A2_UNORM
        packed = np.fromfile(path, dtype="<u4").reshape(height, width)
        rgb = np.stack([(packed >> shift) & 1023 for shift in (0, 10, 20)], axis=2).astype(np.float32) / 1023
    elif fmt in (27, 28, 29, 87, 90, 91):
        rgb = np.fromfile(path, dtype=np.uint8).reshape(height, width, 4)[..., :3].astype(np.float32) / 255
        if fmt in (87, 90, 91):
            rgb = rgb[..., ::-1]
    else:
        raise ValueError(f"Unsupported native color format {fmt}")
    # This is a preview only, not a colorimetric scoring transform. Raw bytes stay
    # untouched. OpenVR Auto assumes gamma for 8-bit components, linear otherwise.
    linear = color_space == 2 or (color_space == 0 and fmt in (10, 24))
    rgb = np.clip(np.nan_to_num(rgb), 0, 1)
    if linear:
        rgb = np.where(rgb <= 0.0031308, 12.92 * rgb, 1.055 * rgb ** (1 / 2.4) - 0.055)
    return np.rint(rgb * 255).astype(np.uint8), "linear-to-sRGB" if linear else "encoded-as-stored"


def audit(directory):
    summaries = []
    for meta_path in sorted(directory.glob("sample-*-pair.txt")):
        metadata = read_metadata(meta_path)
        stem = meta_path.name.removesuffix("-pair.txt")
        width, height = int(metadata["pair_width"]), int(metadata["pair_height"])
        file = lambda suffix: directory / (stem + suffix)
        with Image.open(file("-mask.pgm")) as image:
            mask = np.array(image)
        assert mask.shape == (height, width) and set(np.unique(mask)).issubset({0, 255})
        own_z = np.fromfile(file("-player-depth.f32"), dtype="<f4").reshape(height, width)
        final_z = np.fromfile(file("-native-depth.f32"), dtype="<f4").reshape(height, width)
        fmt = int(metadata["plane2_source"].split(",")[2])
        rgb, transfer = color_preview(file("-native-color.bin"), width, height, fmt, int(metadata["color_space"]))
        if int(metadata["flags"]) & 1:
            rgb = rgb[::-1].copy()  # Normalize submitted V flip into raster/depth coordinates.
        covered = mask != 0
        finite = np.isfinite(own_z) & np.isfinite(final_z)
        valid = finite & (own_z >= 0) & (own_z <= 1) & (final_z >= 0) & (final_z <= 1)
        delta = own_z - final_z
        # Analysis tolerance only. Raw device depth is nonlinear; do not turn
        # this threshold into a distance cutoff or production classification.
        tolerance = 1e-6
        match = covered & valid & (np.abs(delta) <= tolerance)
        occluded = covered & valid & (delta > tolerance)
        closer = covered & valid & (delta < -tolerance)
        summary = {"sample": stem, "sequence": int(metadata["sequence"]),
                   "eye": int(metadata["render_eye"]), "width": width, "height": height,
                   "coverage_pixels": int(covered.sum()), "coverage_percent": float(covered.mean() * 100),
                   "depth_matches": int(match.sum()), "behind_final_depth": int(occluded.sum()),
                   "in_front_of_final_depth": int(closer.sum()),
                   "invalid_covered_depth": int((covered & ~valid).sum()),
                   "device_depth_tolerance": tolerance, "preview_transfer": transfer,
                   "oc_jitter": metadata["jitter"], "flags": int(metadata["flags"])}
        summaries.append(summary)
        Image.fromarray(rgb).save(file("-native-preview.png"))
        # Green=depth agreement, red=behind final depth, magenta=in front/invalid.
        overlay = rgb.astype(np.float32)
        for selected, tint in [(match, (0, 255, 0)), (occluded, (255, 0, 0)),
                               (closer | (covered & ~valid), (255, 0, 255))]:
            overlay[selected] = 0.55 * overlay[selected] + 0.45 * np.array(tint)
        Image.fromarray(np.uint8(overlay)).save(file("-ownership-overlay.png"))
        tiles = [Image.fromarray(rgb), Image.fromarray(np.uint8(overlay))]
        labels = [f'{stem}: native rendered eye {summary["eye"]}, sequence {summary["sequence"]}',
                  "Depth-writing player: green=match; red=behind; magenta=invalid/front"]
        if metadata["pair_revision"] == "2":
            with Image.open(file("-readonly-mask.pgm")) as image:
                candidate = np.array(image)
            assert candidate.shape == mask.shape and set(np.unique(candidate)).issubset({0, 255})
            candidate_z = np.fromfile(file("-readonly-player-depth.f32"), dtype="<f4").reshape(height, width)
            candidate_covered = candidate != 0
            candidate_valid = np.isfinite(candidate_z) & np.isfinite(final_z) & (candidate_z >= 0) & \
                (candidate_z <= 1) & (final_z >= 0) & (final_z <= 1)
            candidate_delta = candidate_z - final_z
            candidate_match = candidate_covered & candidate_valid & (np.abs(candidate_delta) <= tolerance)
            candidate_behind = candidate_covered & candidate_valid & (candidate_delta > tolerance)
            candidate_front = candidate_covered & candidate_valid & (candidate_delta < -tolerance)
            candidate_invalid = candidate_covered & ~candidate_valid
            summary["readonly_candidate"] = {
                "coverage_pixels": int(candidate_covered.sum()),
                "additional_pixels_over_strict": int((candidate_covered & ~covered).sum()),
                "overlap_pixels_with_strict": int((candidate_covered & covered).sum()),
                "depth_matches": int(candidate_match.sum()),
                "behind_final_depth": int(candidate_behind.sum()),
                "in_front_of_final_depth": int(candidate_front.sum()),
                "invalid_covered_depth": int(candidate_invalid.sum()),
                "caveat": metadata["readonly_caveat"],
            }
            candidate_overlay = rgb.astype(np.float32)
            for selected, tint in [(candidate_match, (0, 255, 255)), (candidate_behind, (255, 0, 0)),
                                   (candidate_front | candidate_invalid, (255, 0, 255))]:
                candidate_overlay[selected] = 0.55 * candidate_overlay[selected] + 0.45 * np.array(tint)
            tiles.append(Image.fromarray(np.uint8(candidate_overlay)))
            tiles[-1].save(file("-readonly-overlay.png"))
            labels.append("No-write EQUAL candidate: cyan=match; NOT yet proven ownership")
        tile_height = max(1, round(640 * height / width))
        sheet = Image.new("RGB", (640 * len(tiles), tile_height + 36), (24, 24, 24))
        draw = ImageDraw.Draw(sheet)
        for i, tile in enumerate(tiles):
            sheet.paste(tile.resize((640, tile_height), Image.Resampling.LANCZOS), (i * 640, 36))
            draw.text((i * 640 + 12, 12), labels[i], fill="white")
        sheet.save(file("-comparison.png"))
    if not summaries:
        raise ValueError("No completed pair metadata found")
    report = {"note": "Diagnostic draw coverage, not warp quality scoring or proof of mask completeness. "
                      "Depth matches validate recorded pixels, not missing player geometry.", "samples": summaries}
    (directory / "pair-audit.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    print(json.dumps(audit(args.directory), indent=2))
