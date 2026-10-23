"""Validate bounded native-material captures and preview original data, not a warp."""
import argparse
import json
import re
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw


def metadata(path, *, allow_candidate=False):
    result = {}
    for line in path.read_text().splitlines():
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        if key in result:
            raise ValueError(f"Duplicate metadata: {key}")
        result[key] = value
    candidate = result.get("candidate_player_materials") == "1"
    if result.get("bundle_complete") != "1":
        raise ValueError("Incomplete bundle")
    if candidate:
        if not allow_candidate:
            raise ValueError("Candidate is not a native stereo goal")
        source = int(result["source_eye"])
        if (source not in (0, 1) or result.get("native_eye_bits") != str(1 << source)
                or result.get("full_world_color_frames_limit") != "0"
                or result.get("reference") != "skipped_world_native_player_candidate_NOT_native_goal"):
            raise ValueError("Invalid candidate role metadata")
    elif result.get("native_eye_bits") != "3":
        raise ValueError("Not a complete native stereo bundle")
    if result.get("material_oracle_version") != "1" or result.get("production_input") != "0":
        raise ValueError("Unsupported capture contract")
    return result


def unsigned_float(bits, mantissa_bits):
    exponent = (bits >> mantissa_bits) & 31
    mantissa = bits & ((1 << mantissa_bits) - 1)
    values = np.where(exponent == 0, mantissa / 2.0**mantissa_bits * 2.0**-14,
                      (1 + mantissa / 2.0**mantissa_bits) * np.exp2(exponent.astype(float) - 15))
    return np.where(exponent == 31, np.where(mantissa == 0, np.inf, np.nan), values)


def decode(raw, w, h, fmt):
    if fmt == 62:  # R8_UINT, actual integer values (not normalized)
        return np.frombuffer(raw, np.uint8).reshape(h, w, 1).astype(float)
    if fmt in (27, 28, 29, 87, 90, 91):
        a = np.frombuffer(raw, np.uint8).reshape(h, w, 4).astype(float) / 255
        return a if fmt in (27, 28, 29) else a[..., [2, 1, 0, 3]]
    if fmt == 24:
        a = np.frombuffer(raw, "<u4").reshape(h, w)
        # SSS uses albedo alpha when deriving its sampling radius. Preserve the
        # two-bit alpha even though RGB-only diagnostic previews do not show it.
        return np.stack([*((a >> shift & 1023) / 1023 for shift in (0, 10, 20)),
                         (a >> 30) / 3], -1)
    if fmt == 26:
        a = np.frombuffer(raw, "<u4").reshape(h, w)
        return np.stack([unsigned_float(a & 2047, 6), unsigned_float(a >> 11 & 2047, 6),
                         unsigned_float(a >> 22 & 1023, 5)], -1)
    if fmt in (10, 34, 54):
        return np.frombuffer(raw, "<f2").reshape(h, w, {10: 4, 34: 2, 54: 1}[fmt]).astype(float)
    if fmt == 56:
        return np.frombuffer(raw, "<u2").reshape(h, w, 1).astype(float) / 65535
    if fmt in (44, 45):
        return (np.frombuffer(raw, "<u4").reshape(h, w, 1) & 0xffffff).astype(float) / 0xffffff
    if fmt in (39, 40, 41):
        return np.frombuffer(raw, "<f4").reshape(h, w, 1).astype(float)
    raise ValueError(f"Unsupported DXGI format {fmt}")


def load(path, *, allow_candidate=False, allow_lighting=False):
    meta = metadata(path, allow_candidate=allow_candidate)
    lighting = "lighting_capture_version" in meta
    if lighting and (not allow_lighting or meta["lighting_capture_version"] != "1"):
        raise ValueError("Lighting-only diagnostic is not a full material/stage capture")
    planes, layouts = {}, {}
    total = 0
    for key, layout in meta.items():
        if not key.endswith("_layout"):
            continue
        name = key[:-7]
        if not re.fullmatch(r"[a-z0-9-]+", name):
            raise ValueError("Invalid plane filename")
        w, h, fmt, bpp = map(int, layout.split(","))
        if w <= 0 or h <= 0 or bpp not in (1, 2, 4, 8):
            raise ValueError("Invalid plane size")
        total += w * h * bpp
        if total > 192 * 1024**2:
            raise ValueError("Capture payload exceeds budget")
        file = path.with_name(path.stem + "-" + name + ".bin")
        if file.stat().st_size != w * h * bpp:
            raise ValueError(f"Wrong byte count: {name}")
        planes[name] = file.read_bytes()
        layouts[name] = (w, h, fmt, bpp)
    if total != int(meta["payload_bytes"]) or len(planes) != int(meta["planes"]):
        raise ValueError("Bundle total mismatch")
    required = {"main-depth", "cs-b12"}
    if lighting:
        required.add("lighting-first-t14")
        required.update(f"eye{eye}-mrt{i}" for eye in (0, 1) for i in (0, 2, 3, 6))
    else:
        required.update(f"eye{eye}-{suffix}" for eye in (0, 1)
                        for suffix in [*(f"mrt{i}" for i in range(8)), "sss-depth", "submitted", "submitted-depth", "submitted-motion"])
    if not required <= planes.keys():
        raise ValueError("Missing material/depth/constants/native goal")
    return meta, planes, layouts


def camera_report(meta, planes):
    first, count = map(int, meta["cs-b12_range"].split(","))
    raw = planes["cs-b12"]
    if first < 0 or count < 87 or (first + 87) * 16 > len(raw):
        raise ValueError("FrameBuffer constant range invalid")
    cb = np.frombuffer(raw, "<f4", 87 * 4, first * 16).reshape(87, 4).astype(float)
    if not np.isfinite(cb).all():
        raise ValueError("Nonfinite FrameBuffer constants")
    result = {"layout_source": "installed VR FrameBuffer.hlsli, independently check inverse residual",
              "dynamic_resolution_params2": cb[86].tolist(), "camera_position_adjust": cb[80:82].tolist(),
              "eyes": []}
    for eye in (0, 1):
        vp, inv = cb[16+eye*4:20+eye*4], cb[64+eye*4:68+eye*4]
        result["eyes"].append({"eye": eye, "vp_inverse_max_residual": float(np.max(np.abs(vp @ inv - np.eye(4)))),
                               "view_projection": vp.tolist(), "inverse_view_projection": inv.tolist()})
    return result


def audit(root, output):
    output.mkdir(parents=True, exist_ok=True)
    result = {"capture": str(root.resolve()), "generated_warp": False, "samples": []}
    for path in sorted(root.glob("sample-*.txt")):
        meta, planes, layouts = load(path)
        report = {"sequence": int(meta["sequence"]), "payload_bytes": int(meta["payload_bytes"]),
                  "planes": len(planes), "camera": camera_report(meta, planes), "nonfinite_material_values": {}}
        card = Image.new("RGB", (1200, 1320), (20, 20, 20))
        draw = ImageDraw.Draw(card)
        draw.text((15, 8), "NATIVE references only / top: submitted color; middle: raw albedo; bottom: encoded view normals", fill="white")
        for eye in (0, 1):
            for row, suffix in enumerate(("submitted", "mrt3", "mrt2")):
                name = f"eye{eye}-{suffix}"
                w, h, fmt, _ = layouts[name]
                a = decode(planes[name], w, h, fmt)
                report["nonfinite_material_values"][name] = int((~np.isfinite(a)).sum())
                if suffix == "submitted" and int(meta[f"eye{eye}_submit_flags"]) & 1:
                    a = a[::-1]
                # Display raw encoded color without pretending different stages
                # share a transfer function or have been relit/reprojected.
                rgb = np.nan_to_num(a[..., :3], nan=0, posinf=1, neginf=0)
                image = Image.fromarray(np.round(np.clip(rgb, 0, 1) * 255).astype(np.uint8))
                image.thumbnail((590, 400))
                card.paste(image, (eye*600 + 5, row*430 + 45))
                draw.text((eye*600+10, row*430+27), f"eye {eye} / {suffix} / DXGI {fmt}", fill="white")
        card.save(output / (path.stem + "-native-reference.png"))
        result["samples"].append(report)
    if not result["samples"]:
        raise ValueError("No completed material-oracle samples")
    (output / "audit.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(audit(args.capture, args.output), indent=2))
