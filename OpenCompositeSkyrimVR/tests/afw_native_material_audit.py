"""Audit original-pipeline candidate captures without promoting them to native goals."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from afw_material_oracle_audit import load, decode, camera_report


def clearance_report(meta, eye):
    prefix = f"eye{eye}_"
    count = int(meta[prefix + "candidate_player_draws"])
    all_verified = meta[prefix + "candidate_clear_values_verified"] == "1"
    # Legacy zero-filled metadata is not proof of an actual game clear.
    if prefix + "candidate_required_clear_mask" not in meta:
        return {"clear_values_verified": all_verified, "required_clear_values_verified": None,
                "observed_clear_mask": None, "background_motion_validated": False}
    required = int(meta[prefix + "candidate_required_clear_mask"])
    observed = int(meta[prefix + "candidate_observed_clear_mask"])
    verified = meta[prefix + "candidate_required_clear_values_verified"] == "1"
    if required != 253 or not 0 <= observed <= 255:
        raise ValueError("Unexpected candidate clear policy")
    if verified != (count > 0 and observed & required == required):
        raise ValueError("Required-clear certificate inconsistent with draw count/mask")
    if all_verified != (count > 0 and observed == 255):
        raise ValueError("All-clear certificate inconsistent with draw count/mask")
    if meta[prefix + "candidate_background_motion_validated"] != "0":
        raise ValueError("Shading candidate cannot certify background motion")
    for slot in range(8):
        key = prefix + f"game_clear{slot}"
        if (key in meta) != bool(observed & (1 << slot)):
            raise ValueError("Unobserved clear value fabricated or observed value missing")
        if key in meta:
            value = [float(x) for x in meta[key].split(",")]
            if len(value) != 4 or not np.all(np.isfinite(value)):
                raise ValueError("Invalid original clear value")
    return {"clear_values_verified": all_verified, "required_clear_values_verified": verified,
            "required_clear_mask": required, "observed_clear_mask": observed,
            "background_motion_validated": False}


def submitted_material_rect(meta, eye):
    """Express the original Submit crop in the pre-SSS SBS coordinate domain."""
    w, h = map(int, meta["eye_dimensions"].split(","))
    name = f"eye{eye}-submitted"
    sw, sh, _ = map(int, meta[name + "_source"].split(","))
    left, top, right, bottom = map(int, meta[name + "_rect"].split(","))
    if sw not in (w, 2*w) or sh != h or not (0 <= left < right <= sw and 0 <= top < bottom <= h):
        raise ValueError("Submitted crop source domain mismatch")
    if sw == w:
        left += eye*w; right += eye*w
    if int(meta[f"eye{eye}_submit_flags"]) & 1:
        top, bottom = h-bottom, h-top
    return left, top, right, bottom


def shadow_receipt_report(meta, expected_identity=None):
    if not any(f"eye{eye}_candidate_shadow_draws" in meta for eye in (0, 1)):
        return None
    counts = [int(meta.get(f"eye{eye}_candidate_shadow_draws", "0")) for eye in (0, 1)]
    identities = [int(meta.get(f"eye{eye}_candidate_shadow_reader_identity", "0")) for eye in (0, 1)]
    if (min(counts) <= 0 or counts[0] != counts[1] or min(identities) <= 0 or identities[0] != identities[1]
            or (expected_identity is not None and identities[0] != expected_identity)):
        raise ValueError("Shadow retention did not execute or mismatched reader resource")
    return {"original_producer_draws": counts[0], "reader_identity": identities[0],
            "correct_shadow_texels_certified": False}


def coverage_report(meta, planes, layouts):
    names = {name for name in layouts if name.endswith("-original-write-coverage")}
    if "original_write_coverage_version" not in meta:
        if names:
            raise ValueError("Coverage planes lack contract")
        return {"available": False}
    if (meta["original_write_coverage_version"] != "1" or meta.get("coverage_sequence") != meta.get("sequence")
            or int(meta.get("coverage_draws", "0")) <= 0
            or meta.get("coverage_method") != "original_ps_finite_write_private_mrt0_nan_clear"
            or meta.get("coverage_final_visibility_certified") != "0"
            or meta.get("coverage_motion_endpoints_certified") != "0"
            or names != {f"eye{eye}-original-write-coverage" for eye in (0, 1)}):
        raise ValueError("Invalid original-write coverage contract")
    w, h = map(int, meta["eye_dimensions"].split(","))
    result = {"available": True, "final_visibility_certified": False, "eyes": []}
    for eye in (0, 1):
        name = f"eye{eye}-original-write-coverage"
        cw, ch, fmt, bpp = layouts[name]
        source = tuple(map(int, meta[name+"_source"].split(",")))
        if ((fmt, bpp) != (62, 1) or (cw, ch) != layouts[f"eye{eye}-mrt0"][:2]
                or meta[name+"_rect"] != meta[f"eye{eye}-mrt0_rect"] or source[:2] != (2*w, h)
                or not source[2] or int(meta.get(f"eye{eye}_candidate_coverage_draws", "0")) != int(meta["coverage_draws"])
                or int(meta.get(f"eye{eye}_candidate_player_draws", "0")) != int(meta["coverage_draws"])):
            raise ValueError("Coverage domain/draw receipt mismatch")
        a = np.frombuffer(planes[name], np.uint8)
        if a.size != cw*ch or np.any((a != 0) & (a != 255)):
            raise ValueError("Nonbinary or malformed coverage")
        result["eyes"].append({"eye": eye, "written_pixels_in_crop": int((a == 255).sum()), "crop_pixels": a.size})
    return result


def stage_report(meta, layouts):
    actual = {name for name in layouts if "-post-" in name}
    if "stage_capture_version" not in meta:
        if actual:
            raise ValueError("Stage planes without a stage contract")
        return {"available": False}
    if meta["stage_capture_version"] != "1" or meta.get("post_outputs_are_original_dispatches") != "1":
        raise ValueError("Unsupported stage contract")
    sss = int(meta.get("post_sss_passes", "0"))
    if sss not in (1, 2) or meta.get("post_deferred_passes") != "1":
        raise ValueError("Incomplete stage outputs")
    stages = [f"post-sss-{i + 1}" for i in range(sss)] + ["post-deferred"]
    expected = {f"eye{eye}-{stage}" for eye in (0, 1) for stage in stages}
    if actual != expected:
        raise ValueError("Stage plane set incomplete or unbounded")
    width, height = map(int, meta["eye_dimensions"].split(","))
    wide = "stage_crop_version" in meta
    if wide:
        if (meta["stage_crop_version"] != "1" or meta.get("material_crop") != "full_eye_width_equal_area_lower_band"
                or meta.get("submitted_candidate_isolated_player_layer") != "0"
                or not 0 < int(meta.get("stage_payload_preflight_bytes", "0")) <= 192*1024**2):
            raise ValueError("Invalid wide stage contract")
        band = min(height, 1024**2//width); top = min(height-band, max(0, height*13//20-band//2))
        for eye in (0, 1):
            rect = (eye*width, top, (eye+1)*width, top+band)
            for suffix in [*(f"mrt{i}" for i in range(8)), "sss-depth", "submitted-depth", "submitted-motion", "submitted"]:
                name = f"eye{eye}-{suffix}"
                actual_rect = (submitted_material_rect(meta, eye) if suffix == "submitted" else
                               tuple(map(int, meta[name + "_rect"].split(","))))
                if layouts[name][:2] != (width, band) or actual_rect != rect:
                    raise ValueError("Wide stage plane crop domain mismatch")
    for stage in stages:
        shader = "DeferredCompositeCS.hlsl" if stage == "post-deferred" else "SeparableSSSCS.hlsl"
        if shader not in meta.get(stage + "_label", ""):
            raise ValueError("Stage shader label missing")
        dispatch = tuple(map(int, meta[stage + "_dispatch"].split(",")))
        if dispatch != ((width * 2 + 7) // 8, (height + 7) // 8, 1):
            raise ValueError("Stage dispatch domain mismatch")
        for eye in (0, 1):
            name = f"eye{eye}-{stage}"
            w, h, fmt, bpp = layouts[name]
            if (w, h) != tuple(layouts[f"eye{eye}-mrt0"][:2]) or (fmt, bpp) not in ((26, 4), (28, 4), (10, 8)):
                raise ValueError("Stage layout mismatch")
            if meta[name + "_rect"] != meta[f"eye{eye}-mrt0_rect"]:
                raise ValueError("Stage crop domain mismatch")
            source = tuple(map(int, meta[name + "_source"].split(",")))
            if len(source) != 3 or source[:2] != (2 * width, height):
                raise ValueError("Stage source domain mismatch")
            if stage == "post-deferred" and meta[name + "_source"] != meta[f"eye{eye}-mrt0_source"]:
                raise ValueError("Deferred stage not original main target")
    return {"available": True, "original_dispatch_outputs": True, "sss_passes": sss,
            "deferred_passes": 1, "native_goal_available": False, "stages": stages,
            "wide_crop": wide, "shadow_retention": shadow_receipt_report(meta),
            "submitted_isolated_player_layer": False}


def audit(capture, output):
    output.mkdir(parents=True, exist_ok=True)
    perf = {}
    for line in (capture / "performance.txt").read_text().splitlines():
        if "=" in line and not line.startswith("phase="):
            key, value = line.split("=", 1)
            perf[key] = value
    executed = int(perf.get("benchmark_player_draws", "0")) > 0
    result = {"capture": str(capture.resolve()), "generated_warp": False,
              "native_goal_available": False, "player_benchmark_executed": executed,
              "player_path_cost_measured": executed and perf.get("gpu_cost_comparison_available") == "1",
              "performance": perf, "samples": []}
    for path in sorted(capture.glob("sample-*.txt")):
        meta, planes, layouts = load(path, allow_candidate=True)
        if meta.get("candidate_player_materials") != "1":
            raise ValueError("Expected a candidate, not a full native oracle")
        sample = {"sequence": int(meta["sequence"]), "source_eye": int(meta["source_eye"]),
                  "bytes": int(meta["payload_bytes"]), "planes": len(planes),
                  "camera": camera_report(meta, planes), "stages": stage_report(meta, layouts),
                  "original_write_coverage": coverage_report(meta, planes, layouts), "eyes": []}
        card = Image.new("RGB", (1060, 1170), (20, 20, 20))
        label = ImageDraw.Draw(card)
        label.text((8, 8), "CAPTURED INPUTS / NOT A GENERATED WARP / OMITTED EYE IS NOT A NATIVE GOAL", fill="white")
        for eye in (0, 1):
            count = int(meta[f"eye{eye}_candidate_player_draws"])
            er = {"eye": eye, "role": "native_source" if eye == sample["source_eye"] else "omitted_world_candidate",
                  "candidate_player_draws": count, **clearance_report(meta, eye),
                  "materials": {}}
            for slot in range(8):
                name = f"eye{eye}-mrt{slot}"; w, h, fmt, _ = layouts[name]
                a = decode(planes[name], w, h, fmt)
                er["materials"][name] = {"nonfinite": int((~np.isfinite(a)).sum()),
                    "nonzero_pixels": int(np.any(a != 0, axis=-1).sum())}
            for row, suffix in enumerate(("submitted", "mrt3", "mrt6")):
                name = f"eye{eye}-{suffix}"; w, h, fmt, _ = layouts[name]
                a = decode(planes[name], w, h, fmt)
                if suffix == "submitted" and int(meta[f"eye{eye}_submit_flags"]) & 1:
                    a = a[::-1]
                rgb = np.nan_to_num(a[..., :3], nan=0, posinf=1, neginf=0)
                pic = Image.fromarray(np.rint(np.clip(rgb, 0, 1)*255).astype(np.uint8))
                pic.thumbnail((510, 340))
                card.paste(pic, (eye*530+5, row*380+60))
                label.text((eye*530+5, row*380+30), f"eye {eye} {er['role']} / {suffix}", fill="white")
                label.text((eye*530+5, row*380+44), f"candidate draws: {count} / original encoded values", fill="white")
            sample["eyes"].append(er)
        if sample["original_write_coverage"]["available"]:
            coverage_card = Image.new("RGB", (1300, 550), (20, 20, 20))
            coverage_label = ImageDraw.Draw(coverage_card)
            coverage_label.text((8, 8), "Original Submit crop + original-PS write coverage (green). Not a generated warp.", fill="white")
            for eye in (0, 1):
                name = f"eye{eye}-submitted"; w, h, fmt, _ = layouts[name]
                rgb = decode(planes[name], w, h, fmt)[..., :3]
                if int(meta[f"eye{eye}_submit_flags"]) & 1:
                    rgb = rgb[::-1]
                mask = np.frombuffer(planes[f"eye{eye}-original-write-coverage"], np.uint8).reshape(h, w) != 0
                dw, dh, df, _ = layouts["main-depth"]
                z = decode(planes["main-depth"], dw, dh, df)[..., 0]
                left, top, right, bottom = map(int, meta[f"eye{eye}-mrt0_rect"].split(","))
                name = f"eye{eye}-submitted-depth"; zw, zh, zf, _ = layouts[name]
                final_z = decode(planes[name], zw, zh, zf)[..., 0]
                same = np.isfinite(final_z) & (np.abs(z[top:bottom, left:right] - final_z) <= 2 / 0xffffff)
                sample["original_write_coverage"]["eyes"][eye]["depth_changed_covered_pixels"] = int((mask & ~same).sum())
                a = np.clip(np.nan_to_num(rgb), 0, 1)
                overlay = a.copy(); overlay[mask] = .6 * overlay[mask] + .4 * np.array([0, 1, 0])
                for row, pixels in enumerate((a, overlay)):
                    pic = Image.fromarray(np.rint(pixels * 255).astype(np.uint8))
                    pic.thumbnail((640, 220)); coverage_card.paste(pic, (eye * 650 + 5, 55 + row * 235))
                coverage_label.text((eye * 650 + 5, 32), f"eye {eye}, covered={mask.sum()}, changed depth={(mask & ~same).sum()}", fill="white")
            coverage_card.save(output / (path.stem + "-coverage-overlay.png"))
        card.save(output / (path.stem + "-candidate-inputs.png"))
        result["samples"].append(sample)
    (output / "audit.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("capture", type=Path); p.add_argument("--output", type=Path, required=True)
    a = p.parse_args()
    r = audit(a.capture, a.output)
    print(json.dumps({"samples": len(r["samples"]), "bytes": sum(s["bytes"] for s in r["samples"]),
                      "player_benchmark_executed": r["player_benchmark_executed"],
                      "player_path_cost_measured": r["player_path_cost_measured"],
                      "output": str(a.output.resolve())}, indent=2))
