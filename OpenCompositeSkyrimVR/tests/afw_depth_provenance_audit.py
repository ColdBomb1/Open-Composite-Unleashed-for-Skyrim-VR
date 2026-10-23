"""Strict offline reader for passive AFWDepthProvenance1 captures.

Producer counters are observer invocations, not unique GPU draws. Matrix slot
names are installed-shader layout hypotheses; both raw and transposed storage
orientations are reported, never selected by a guessed near-plane value.
"""
import argparse
import hashlib
import json
import re
import struct
from pathlib import Path

import numpy as np

BUDGET = 16 << 20
META_LIMIT = 1 << 20
PREFIX = r"(?:retained|ordinary|depth-tested-nonwriter)-[1-9][0-9]*"


def need(condition, message):
    if not condition:
        raise ValueError(message)


def read_bounded(path, limit):
    need(path.is_file() and not path.is_symlink(), f"missing or linked file: {path}")
    need(path.stat().st_size <= limit, f"file budget: {path.name}")
    raw = path.read_bytes()
    need(len(raw) <= limit, f"file grew beyond budget: {path.name}")
    return raw


def fields(raw):
    result = {}
    for line in raw.decode("ascii").splitlines():
        if not line:
            continue
        need("=" in line, "malformed field")
        key, value = line.split("=", 1)
        need(re.fullmatch(r"[a-zA-Z0-9_-]+", key) and key not in result, "duplicate or invalid field")
        result[key] = value
    return result


def uint(value, maximum=(1 << 64) - 1):
    need(re.fullmatch(r"[0-9]+", value) is not None, "invalid unsigned integer")
    number = int(value)
    need(number <= maximum, "integer range")
    return number


def numeric(value, count):
    parts = value.split(",")
    need(len(parts) == count, "numeric field length")
    result = np.array([float(x) for x in parts], np.float64)
    need(np.isfinite(result).all(), "nonfinite numeric field")
    return result


def parse_metadata(raw):
    """Camera payloads are length-framed; repeated keys belong to their eye."""
    global_lines, cameras = [], {}
    pos = 0
    while pos < len(raw):
        end = raw.find(b"\n", pos)
        need(end >= 0, "unterminated metadata line")
        line = raw[pos:end]
        pos = end + 1
        if not line.startswith(b"camera_eye="):
            global_lines.append(line)
            continue
        eye = uint(line.split(b"=", 1)[1].decode("ascii"), 1)
        need(eye not in cameras, "duplicate camera eye")
        end = raw.find(b"\n", pos)
        need(end >= 0 and raw[pos:end].startswith(b"camera_metadata_bytes="), "missing camera byte count")
        size = uint(raw[pos:end].split(b"=", 1)[1].decode("ascii"), 65536)
        pos = end + 1
        need(pos + size < len(raw) and raw[pos+size:pos+size+1] == b"\n", "camera framing mismatch")
        cameras[eye] = fields(raw[pos:pos+size])
        pos += size + 1
    return fields(b"\n".join(global_lines)), cameras


def parse_manifest(raw):
    ordinary, resources = [], []
    for line in raw.decode("ascii").splitlines():
        if line.startswith(("plane=", "blob=")):
            words = line.split()
            first = words[0].split("=", 1)
            values = fields("\n".join(words[1:]).encode("ascii"))
            values.update(kind=first[0], name=first[1])
            resources.append(values)
        else:
            ordinary.append(line)
    return fields("\n".join(ordinary).encode("ascii")), resources


def projection(matrix):
    """Qualify only a standard row-vector D3D perspective structure."""
    p = np.asarray(matrix, np.float64)
    if p.shape != (4, 4) or not np.isfinite(p).all():
        return {"qualified": False, "reason": "nonfinite_or_bad_shape"}
    if abs(p[2, 3]) < 1e-8:
        return {"qualified": False, "reason": "not_perspective_form"}
    p = p / abs(p[2, 3])
    allowed = np.zeros((4, 4), bool)
    for i, j in ((0, 0), (1, 1), (2, 0), (2, 1), (2, 2), (2, 3), (3, 2)):
        allowed[i, j] = True
    tolerance = max(1e-5, np.max(np.abs(p)) * 1e-6)
    if np.max(np.abs(p[~allowed])) > tolerance or abs(p[0, 0]) < 1e-8 or abs(p[1, 1]) < 1e-8:
        return {"qualified": False, "reason": "noncanonical_perspective_structure"}
    a = float(p[2, 2] * p[2, 3])
    b = float(p[3, 2])
    if abs(a) < 1e-12:
        return {"qualified": False, "reason": "degenerate_depth_mapping"}
    at_zero = -b / a
    at_one = b / (1 - a) if abs(1 - a) > 1e-12 else None
    if at_zero <= 0 or (at_one is not None and at_one <= 0):
        return {"qualified": False, "reason": "nonpositive_depth_endpoints"}
    return {"qualified": True, "clip_w_view_z_sign": int(np.sign(p[2, 3])),
            "distance_at_ndc_z_0": at_zero, "distance_at_ndc_z_1": at_one,
            "near": min(at_zero, at_one) if at_one is not None else at_zero,
            "far": max(at_zero, at_one) if at_one is not None else None,
            "infinite_far": at_one is None,
            "depth_order": "forward" if at_one is None or at_zero < at_one else "reversed",
            "viewport_depth_range_not_applied": True}


def matrix_slot(blob, first, count, register):
    """Context1 offsets are in 16-byte registers, before logical c-registers."""
    if register + 4 > count:
        return None, "outside_shader_visible_range"
    begin = (first + register) * 16
    if begin + 64 > len(blob):
        return None, "outside_captured_buffer_bytes"
    raw = np.frombuffer(blob[begin:begin+64], "<f4").astype(np.float64).reshape(4, 4)
    if not np.isfinite(raw).all():
        return None, "nonfinite_matrix_bytes"
    return raw, None


def scalar_comparison(p, scalars):
    if not p.get("qualified") or not scalars:
        return {"available": False}
    return {"available": True, "near_minus_submitted_scalar": p["near"] - scalars["near"],
            "near_over_submitted_scalar": p["near"] / scalars["near"],
            "far_minus_submitted_scalar": p["far"] - scalars["far"] if p["far"] is not None else None,
            "projection_form_qualified_not_shader_layout_proven": True}


def camera_summary(c, eye, manifest):
    for key, expected in (("submit_eye", eye), ("sequence", uint(manifest["sequence"])),
                          ("world_eye", uint(manifest["world_eye"]))):
        if key in c:
            need(uint(c[key]) == expected, "camera/sample identity mismatch")
    summary = {"raw_fields": c, "matrix_orientations": {}}
    matrices = {}
    for name in ("rss_view", "rss_view_projection"):
        if name in c and c[name] != "unavailable":
            matrices[name] = numeric(c[name], 16).reshape(4, 4)
    for name in ("actor_position", "camera_position"):
        if name in c and c[name] != "unavailable":
            numeric(c[name], 3)
    if "camera_near_scalar" in c or "camera_far_scalar" in c:
        near = numeric(c["camera_near_scalar"], 1)[0]
        far = numeric(c["camera_far_scalar"], 1)[0]
        need(0 < near < far, "camera scalar range")
        summary["submitted_scalars"] = {"near": float(near), "far": float(far)}
    if len(matrices) == 2:
        for label, transpose in (("rss_raw_rows", False), ("rss_transposed_rows", True)):
            view = matrices["rss_view"].T if transpose else matrices["rss_view"]
            vp = matrices["rss_view_projection"].T if transpose else matrices["rss_view_projection"]
            condition = float(np.linalg.cond(view))
            if not np.isfinite(condition) or condition > 1e10:
                summary["matrix_orientations"][label] = {"qualified": False, "reason": "singular_or_ill_conditioned_view"}
            else:
                projected = projection(np.linalg.solve(view, vp))
                summary["matrix_orientations"][label] = projected
                projected["submitted_scalar_comparison"] = scalar_comparison(projected, summary.get("submitted_scalars"))
    return summary, matrices


def producer_summary(prefix, record, blob, cameras):
    first, count = [uint(v, 4096) for v in record["vs_b12_range"].split(",")] if "vs_b12_range" in record else (0, 0)
    width = uint(record.get("vs_b12_byte_width", "0"), 65536)
    if blob is not None:
        need(width == len(blob) and width > 0 and width % 16 == 0, "constant buffer byte width mismatch")
        need(count > 0 and first * 16 < width, "constant buffer range starts outside captured buffer")
    result = {"prefix": prefix, "raw_fields": record,
              "shader_layout_not_proven_by_pointer_identity": True,
              "observer_record_not_unique_draw": True,
              "matrix_slots": {}, "viewport_categories": []}
    vp = record["viewports"].split(";")
    need(uint(vp[0], 16) == len(vp) - 1, "viewport count mismatch")
    for item in vp[1:]:
        v = numeric(item, 6)
        need(v[2] >= 0 and v[3] >= 0 and 0 <= v[4] <= 1 and 0 <= v[5] <= 1, "viewport range")
        result["viewport_categories"].append({"xywh_min_max_depth": v.tolist(),
                    "standard_depth_range": bool(v[4] == 0 and v[5] == 1)})
    result["raster_bias"] = {}
    for key in ("effective_raster", "original_game_raster"):
        # Keep the 64-bit identity textual instead of rounding through float.
        parts = record[key].split(",")
        need(len(parts) == 11, "raster field count")
        uint(parts[0])
        r = numeric(",".join(parts[1:]), 10)
        result["raster_bias"][key] = {"depth_bias": float(r[3]), "depth_bias_clamp": float(r[4]),
                                     "slope_scaled_depth_bias": float(r[5]),
                                     "nonzero_bias": bool(np.any(r[3:6] != 0))}
    if blob is None:
        need("vs_b12_omission" in record, "constant blob absent without omission receipt")
        result["constant_omission"] = record["vs_b12_omission"]
        return result
    result["constant_sha256"] = hashlib.sha256(blob).hexdigest()
    result["constant_range"] = {"first_register": first, "register_count": count,
                               "range_extends_beyond_physical_buffer": (first + count) * 16 > width}
    for register, layout in ((8, "projection_eye_0_hypothesis"), (12, "projection_eye_1_hypothesis"),
                             (16, "view_projection_eye_0_hypothesis"), (20, "view_projection_eye_1_hypothesis")):
        raw, reason = matrix_slot(blob, first, count, register)
        if raw is None:
            result["matrix_slots"][f"c{register}"] = {"available": False, "reason": reason}
            continue
        slot = {"available": True, "layout": layout, "raw_rows": raw.tolist(), "orientations": {}}
        for orientation, candidate in (("raw_rows_as_row_vector", raw), ("raw_transposed_to_row_vector", raw.T)):
            details = {"direct_projection_form": projection(candidate), "rss_comparisons": []}
            for eye, (camera, matrices) in cameras.items():
                if len(matrices) != 2:
                    continue
                for rss_orientation, transpose in (("rss_raw_rows", False), ("rss_transposed_rows", True)):
                    view = matrices["rss_view"].T if transpose else matrices["rss_view"]
                    vp = matrices["rss_view_projection"].T if transpose else matrices["rss_view_projection"]
                    comparison = {"eye": eye, "rss_orientation": rss_orientation,
                                  "max_abs_to_rss_view_projection": float(np.max(np.abs(candidate - vp))),
                                  "direct_projection_submitted_scalars": scalar_comparison(details["direct_projection_form"], camera.get("submitted_scalars"))}
                    condition = float(np.linalg.cond(view))
                    if np.isfinite(condition) and condition <= 1e10:
                        p = np.linalg.solve(view, vp)
                        comparison["max_abs_to_rss_projection"] = float(np.max(np.abs(candidate - p)))
                        derived = projection(np.linalg.solve(view, candidate))
                        comparison["projection_if_candidate_is_view_projection"] = derived
                        derived["submitted_scalar_comparison"] = scalar_comparison(derived, camera.get("submitted_scalars"))
                    details["rss_comparisons"].append(comparison)
            slot["orientations"][orientation] = details
        result["matrix_slots"][f"c{register}"] = slot
    return result


def load_sample(path):
    path = Path(path)
    manifest_raw = read_bounded(path / "manifest.txt", META_LIMIT)
    metadata_raw = read_bounded(path / "metadata.txt", META_LIMIT)
    m, resources = parse_manifest(manifest_raw)
    need(m.get("format") == "AFWDepthProvenance1" and m.get("status") == "complete" and m.get("error") == "", "incomplete sample")
    need(m.get("io_error", "0") == "0" and m.get("final_eye_mask") == "3", "I/O failure or missing final eye")
    need(m.get("complete_producer_coverage") == "0", "unexpected complete coverage claim")
    index, eye = uint(m["sample"], 1), uint(m["world_eye"], 1)
    need(index == eye and path.name == f"sample-{index}-world-eye-{eye}", "sample eye/name mismatch")
    width, height = uint(m["full_width"], 32768), uint(m["full_height"], 16384)
    need(width >= 2 and width % 2 == 0 and height > 0, "invalid full depth grid")
    payload = uint(m["payload_bytes"], BUDGET)
    meta, camera_fields = parse_metadata(metadata_raw)
    need(meta.get("format") == m["format"] and meta.get("sequence") == m["sequence"] and meta.get("world_eye") == m["world_eye"], "metadata identity mismatch")
    need(meta.get("render_policy_changes") == "0" and meta.get("native_goal") == "0" and meta.get("per_draw_before_after_depth") == "0", "unsupported capture semantics")
    need(set(camera_fields) == {0, 1}, "missing camera section")
    cameras = {eye: camera_summary(c, eye, m) for eye, c in camera_fields.items()}
    for c in camera_fields.values():
        if "main_depth_identity" in c:
            need(c["main_depth_identity"] == meta.get("main_depth_identity"), "camera/main depth identity mismatch")
    records = {}
    for key, value in meta.items():
        match = re.fullmatch(f"({PREFIX})_(.+)", key)
        if match:
            records.setdefault(match[1], {})[match[2]] = value
    need(len(records) <= 72 and len(resources) <= 74, "resource/record budget")
    blobs, depths, seen = {}, {}, set()
    total = len(metadata_raw)
    for r in resources:
        name = r["name"]
        need(name not in seen, "duplicate resource")
        seen.add(name)
        size = uint(r["bytes"], BUDGET)
        total += size
        need(total <= BUDGET, "aggregate payload budget")
        if r["kind"] == "blob":
            match = re.fullmatch(f"({PREFIX})-vs-b12", name)
            need(match is not None and match[1] in records and 0 < size <= 65536, "invalid constant blob name/size")
            raw = read_bounded(path / (name + ".bin"), 65536)
            need(len(raw) == size, "constant file size mismatch")
            blobs[match[1]] = raw
        else:
            match = re.fullmatch(r"final-depth-eye-([01])", name)
            need(match is not None, "invalid depth plane name")
            plane_eye = int(match[1])
            w, h = min(256, width // 2), min(256, height)
            x = plane_eye * (width // 2) + (width // 2 - w) // 2
            y = min(height - h, max(height * 65 // 100 - h // 2, 0))
            expected = {"x": x, "y": y, "width": w, "height": h, "full_width": width, "full_height": height, "format": 41}
            need(all(uint(r[k]) == value for k, value in expected.items()), "final depth crop/grid mismatch")
            need(size == w * h * 4, "final depth payload size")
            raw = read_bounded(path / (name + ".afw"), 36 + 256 * 256 * 4)
            need(len(raw) == 36 + size, "AFWTEX exact file size")
            need(struct.unpack("<8s7I", raw[:36]) == (b"AFWTEX1\0", 1, 36, w, h, 41, 4, w * 4), "AFWTEX header mismatch")
            z = np.frombuffer(raw[36:], "<f4")
            finite = np.isfinite(z)
            depths[plane_eye] = {"crop": expected, "pixels": len(z), "nonfinite": int((~finite).sum()),
                                "outside_0_1": int((finite & ((z < 0) | (z > 1))).sum()),
                                "physical_depth_qualified": bool(finite.all() and ((z >= 0) & (z <= 1)).all()),
                                "finite_depth_min_median_max": np.quantile(z[finite], [0, .5, 1]).tolist() if finite.any() else None,
                                "sha256": hashlib.sha256(raw).hexdigest()}
    need(total == payload, "payload accounting mismatch")
    need(set(depths) == {0, 1}, "missing final depth plane")
    omissions = 0
    for cls, prefix, cap in (("retained", "retained-", 32), ("ordinary", "ordinary-", 32),
                             ("depth_tested_nonwriter", "depth-tested-nonwriter-", 8)):
        number = sum(k.startswith(prefix) for k in records)
        need(number == uint(m[cls + "_sampled"], cap), "record count mismatch")
        seen_key = cls + ("_draws_seen" if cls == "depth_tested_nonwriter" else "_writers_seen")
        need(uint(m[seen_key]) == number + uint(m[cls+"_not_sampled"]) + uint(m[cls+"_predicate_omissions"]), "observer accounting mismatch")
        omissions += uint(m[cls+"_not_sampled"]) + uint(m[cls+"_predicate_omissions"])
    need(uint(m["sampling_truncated"], 1) == int(omissions != 0), "sampling truncation flag mismatch")
    producers = []
    for prefix, record in records.items():
        need(uint(record["ordinal"]) == int(prefix.rsplit("-", 1)[1]), "record ordinal mismatch")
        need(record["depth_writer"] == ("0" if prefix.startswith("depth-tested") else "1"), "writer classification mismatch")
        producers.append(producer_summary(prefix, record, blobs.get(prefix), cameras))
    return {"sample_path": str(path.resolve()), "manifest": m, "global_metadata": meta,
            "camera_sections": {str(eye): s for eye, (s, _) in cameras.items()},
            "final_depth": depths, "producers": producers,
            "physical_depth_qualified": all(d["physical_depth_qualified"] for d in depths.values()),
            "native_world_goal": False, "complete_producer_coverage": False,
            "records_may_repeat_original_gpu_draw": True,
            "matrix_layout_and_orientation_are_explicit_candidates_not_shader_reflection": True}


def audit(capture):
    capture = Path(capture)
    receipt = fields(read_bounded(capture / "capture.txt", META_LIMIT))
    schedule = fields(read_bounded(capture / "schedule.txt", META_LIMIT))
    need(receipt.get("format") == "AFWDepthProvenance1" and receipt.get("passive") == "1" and receipt.get("request") == "consumed", "invalid capture receipt")
    need(receipt.get("render_policy_changes") == "0" and receipt.get("per_draw_before_after_depth") == "0", "unsupported receipt semantics")
    need(schedule.get("selected") == "2" and schedule.get("completed") == "2" and schedule.get("expected") == "2" and schedule.get("failure") == "", "incomplete capture schedule")
    need({p.name for p in capture.glob("sample-*") if p.is_dir()} == {"sample-0-world-eye-0", "sample-1-world-eye-1"}, "unexpected sample directories")
    samples = [load_sample(capture / f"sample-{i}-world-eye-{i}") for i in (0, 1)]
    seq = [uint(s["manifest"]["sequence"], 0xffffffff) for s in samples]
    need(seq[0] != seq[1], "both samples have identical sequence")
    elapsed = [uint(s["manifest"]["elapsed_ms"], 65000) for s in samples]
    need(elapsed[0] >= 10000 and elapsed[1] >= 12000 and elapsed[1] >= elapsed[0] + 1000, "sample schedule mismatch")
    return {"capture": str(capture.resolve()), "receipt": receipt, "schedule": schedule,
            "samples": samples, "native_world_goal": False,
            "depth_ratio_is_not_near_plane_evidence": True}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("capture", type=Path)
    p.add_argument("--output", type=Path, required=True)
    args = p.parse_args()
    report = audit(args.capture)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    print(f"Validated two samples; report: {args.output.resolve()}")
    print("Observer records may repeat; matrix layouts/orientations are candidates; no native-world goal.")
    if not all(sample["physical_depth_qualified"] for sample in report["samples"]):
        print("WARNING: final depth contains nonfinite/out-of-range values; structurally decoded but not physical-depth evidence.")


if __name__ == "__main__":
    main()
