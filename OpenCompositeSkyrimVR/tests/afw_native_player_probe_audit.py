"""Validate NativePlayer raw bundles. Nonempty is not production readiness."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw


def decode_unsigned_float(bits, mantissa_bits):
    """DXGI unsigned 5-exponent-bit float component, preserving NaN/Inf."""
    bits = np.asarray(bits, dtype=np.uint32)
    mantissa = (bits & ((1 << mantissa_bits) - 1)).astype(np.float32)
    exponent = (bits >> mantissa_bits).astype(np.int32)
    value = np.ldexp(1.0 + mantissa / (1 << mantissa_bits), exponent - 15)
    value = np.where(exponent == 0, np.ldexp(mantissa, -14 - mantissa_bits), value)
    return np.where(exponent == 31, np.where(mantissa == 0, np.inf, np.nan), value)


def decode_r11g11b10(packed):
    return np.stack((decode_unsigned_float(packed & 0x7ff, 6),
                     decode_unsigned_float((packed >> 11) & 0x7ff, 6),
                     decode_unsigned_float((packed >> 22) & 0x3ff, 5)), axis=-1)


def channel_stats(values):
    finite = np.isfinite(values).all(axis=-1)
    result = {"pixels": len(values), "nonfinite_pixels": int((~finite).sum())}
    if finite.any():
        valid = values[finite]
        result.update(min=valid.min(axis=0).tolist(), max=valid.max(axis=0).tolist(),
                      median=np.median(valid, axis=0).tolist(),
                      p01=np.percentile(valid, 1, axis=0).tolist(),
                      p99=np.percentile(valid, 99, axis=0).tolist())
    return result


def srgb_preview(linear):
    """Diagnostic display mapping only, NOT Skyrim's final color pipeline."""
    linear = np.clip(np.nan_to_num(linear, nan=0, posinf=1, neginf=0), 0, 1)
    mapped = np.where(linear <= 0.0031308, 12.92 * linear,
                      1.055 * np.power(linear, 1 / 2.4) - 0.055)
    return np.rint(mapped * 255).astype(np.uint8)


def same_stage_audit(root, prefix, meta, output=None):
    if meta.get("same_stage_ready") != "1":
        return {"available": False, "reason": meta.get("same_stage_failure", "not_captured")}
    assert meta["same_stage_eye"] == meta["real_eye"], "Same-stage reference belongs to wrong eye"
    assert meta["same_stage_draw"] == meta["accepted"], "Private inputs changed after reference snapshot"
    w, h, fmt, bpp = map(int, meta["player-depth"].split(","))
    if (fmt, bpp) != (44, 4) or w % 2:
        return {"available": False, "reason": "unsupported_same_stage_depth_format"}
    assert meta["same-stage-main-depth"] == meta["player-depth"]
    eye_width, eye = w // 2, int(meta["real_eye"])
    assert eye in (0, 1)
    crop = slice(eye * eye_width, (eye + 1) * eye_width)
    private = (np.memmap(root / f"{prefix}-player-depth.bin", "<u4", "r", shape=(h, w))[:, crop] & 0xffffff)
    native = (np.memmap(root / f"{prefix}-same-stage-main-depth.bin", "<u4", "r", shape=(h, w))[:, crop] & 0xffffff)
    covered = private != 0xffffff
    delta = native.astype(np.int32) - private.astype(np.int32)
    matches = covered & (np.abs(delta) <= 1)
    result = {"available": True, "private_depth_covered": int(covered.sum()),
              "depth_byte_value_identical_pixels": int((covered & (delta == 0)).sum()),
              "depth_max_abs_D24_units": int(np.abs(delta[covered]).max()) if covered.any() else None,
              "depth_agree_within_one_D24_unit": int(matches.sum()),
              "native_depth_closer": int((covered & (delta < -1)).sum()),
              "native_depth_farther": int((covered & (delta > 1)).sum()),
              "scope": "Real eye only, depth-agreeing private geometry; not alpha recall or motion endpoint proof"}
    # Even when world geometry occludes the player, report the depth mismatch;
    # do not score that background's color/MVs as a failure of private shading.
    for role, field in (("color", "same_stage_color_index"), ("raw_motion", "same_stage_motion_index")):
        index = int(meta[field])
        pname, nname = f"player-mrt{index}", f"same-stage-real-eye-mrt{index}"
        pw, ph, pf, pb = map(int, meta[pname].split(","))
        assert (pw, ph) == (w, h)
        assert meta[nname] == f"{eye_width},{h},{pf},{pb}"
        p = np.memmap(root / f"{prefix}-{pname}.bin", "u1", "r", shape=(h, w, pb))[:, crop][matches]
        n = np.memmap(root / f"{prefix}-{nname}.bin", "u1", "r", shape=(h, eye_width, pb))[matches]
        stats = {"pixels": len(p), "byte_identical_pixels": int(np.all(p == n, axis=-1).sum())}
        if len(p):
            stats["byte_identical_fraction"] = stats["byte_identical_pixels"] / len(p)
        if role == "color" and pf == 26 and pb == 4:
            a, b = decode_r11g11b10(p.view("<u4").reshape(-1)), decode_r11g11b10(n.view("<u4").reshape(-1))
        elif role == "color" and pf == 28 and pb == 4:
            a, b = p[:, :3].astype(np.float32) / 255, n[:, :3].astype(np.float32) / 255
        elif role == "raw_motion" and pf == 34 and pb == 4:
            a, b = p.view("<f2").astype(np.float32), n.view("<f2").astype(np.float32)
        else:
            a = b = None
            stats["decoded_comparison"] = "unsupported_format_byte_comparison_only"
        if a is not None:
            valid = np.isfinite(a).all(axis=-1) & np.isfinite(b).all(axis=-1)
            stats["nonfinite_pairs"] = int((~valid).sum())
            if valid.any():
                error = np.abs(a[valid] - b[valid])
                stats["mean_abs_channels"] = error.mean(axis=0, dtype=np.float64).tolist()
                stats["max_abs_channels"] = error.max(axis=0).tolist()
        if output is not None and role == "color" and pf == 26 and pb == 4:
            # The shared mask is a comparison ROI, NOT an independently measured
            # native coverage oracle. Neither panel is a final generated warp.
            replay_preview = np.full((h, eye_width, 3), 24, np.uint8)
            native_preview = replay_preview.copy()
            replay_preview[matches] = srgb_preview(a)
            native_preview[matches] = srgb_preview(b)
            assert meta["reference-real-eye-color"] == f"{eye_width},{h},28,4"
            final = np.memmap(root / f"{prefix}-reference-real-eye-color.bin", "u1", "r",
                              shape=(h, eye_width, 4))[..., :3].copy()
            final[~matches] = 24
            side, header = 600, 64
            card = Image.new("RGB", (side * 3, side + header), (24, 24, 24))
            labels = ("Game raw player color at matching draw stage",
                      "Our replay raw player color: same stage", "Game final submitted player color")
            draw = ImageDraw.Draw(card)
            for i, (pixels, label) in enumerate(zip((native_preview, replay_preview, final), labels)):
                card.paste(Image.fromarray(pixels).resize((side, side), Image.Resampling.LANCZOS), (i * side, header))
                draw.text((i * side + 10, 10), label, fill="white")
            draw.text((10, 30), f"{prefix}; real eye {eye}; shared depth-agreeing private-player ROI (not an alpha oracle)", fill="white")
            draw.text((10, 47), "Raw panels: clamp [0,1] + sRGB display only; right panel already contains game postprocessing", fill="white")
            card.save(output / f"{prefix}-same-stage-comparison.png")
        result[role] = stats
    return result


def layer_audit(root, prefix, meta, output):
    w, h, fmt, bpp = map(int, meta["player-depth"].split(","))
    if (fmt, bpp) != (44, 4) or w % 2:
        return {"skipped": "Unsupported private depth layout"}
    packed_depth = np.memmap(root / f"{prefix}-player-depth.bin", "<u4", "r", shape=(h, w))
    depth24 = packed_depth & 0xffffff
    covered = depth24 != 0xffffff
    eye_width = w // 2
    eye = int(meta["real_eye"])
    assert eye in (0, 1)
    eye_slice = slice(eye * eye_width, (eye + 1) * eye_width)
    native_layout = tuple(map(int, meta["reference-real-eye-depth"].split(",")))
    assert native_layout == (eye_width, h, 41, 4), native_layout
    native_depth = np.memmap(root / f"{prefix}-reference-real-eye-depth.bin",
                             "<f4", "r", shape=(h, eye_width))
    mask = covered[:, eye_slice]
    error = np.abs(depth24[:, eye_slice][mask].astype(np.float64) / 0xffffff
                   - native_depth[mask].astype(np.float64))
    result = {"real_eye_depth": {"covered_pixels": int(mask.sum()),
                               "scope": "Private-covered pixels only; no recall/alpha or skipped-eye oracle"}}
    if len(error):
        result["real_eye_depth"].update(max_abs=float(error.max()), mean_abs=float(error.mean()),
                                       fraction_below_1e_5=float((error < 1e-5).mean()))
    if meta.get("player-mrt1") == f"{w},{h},34,4":
        motion = np.memmap(root / f"{prefix}-player-mrt1.bin", "<f2", "r", shape=(h, w, 2))
        result["mrt1_raw_channels_per_eye"] = [channel_stats(motion[:, e * eye_width:(e + 1) * eye_width]
            [covered[:, e * eye_width:(e + 1) * eye_width]].astype(np.float32)) for e in range(2)]
        result["motion_note"] = "Raw half-float channels, no MV unit/sign/time or cross-eye endpoint validation"
    if meta.get("player-mrt0") != f"{w},{h},26,4":
        return result
    raw_color = np.memmap(root / f"{prefix}-player-mrt0.bin", "<u4", "r", shape=(h, w))
    result["mrt0_covered_raw_rgb"] = channel_stats(decode_r11g11b10(raw_color[covered]))
    result["mrt0_zero_inside_coverage_per_eye"] = [int(np.count_nonzero(
        (raw_color[:, e * eye_width:(e + 1) * eye_width] == 0) &
        covered[:, e * eye_width:(e + 1) * eye_width])) for e in range(2)]
    result["mrt0_nonzero_outside_coverage"] = int(np.count_nonzero((raw_color != 0) & ~covered))

    # Compare alignment on the *same real eye*. Do not use the opposite native eye
    # or claim that a depth-derived silhouette proves alpha coverage completeness.
    assert meta["reference-real-eye-color"] == f"{eye_width},{h},28,4"
    native = np.memmap(root / f"{prefix}-reference-real-eye-color.bin", "u1", "r",
                       shape=(h, eye_width, 4))[..., :3]
    raw_rgb = srgb_preview(decode_r11g11b10(raw_color[:, eye_slice]))
    raw_rgb[~mask] = 24
    interior = mask.copy()
    interior[0, :] = interior[-1, :] = False
    interior[:, 0] = interior[:, -1] = False
    interior[1:-1, 1:-1] &= (mask[:-2, 1:-1] & mask[2:, 1:-1] & mask[1:-1, :-2] & mask[1:-1, 2:])
    # A slightly thicker outline survives downsampling; it is display-only.
    edge = mask & ~interior
    padded = np.pad(edge, 2)
    for y in range(5):
        for x in range(5):
            edge |= padded[y:y + h, x:x + eye_width]
    outline = np.array(native, copy=True)
    outline[edge] = (0, 255, 160)
    side, header = 600, 62
    card = Image.new("RGB", (side * 3, side + header), (24, 24, 24))
    draw = ImageDraw.Draw(card)
    labels = ["Native submitted reference (real eye)",
              "Private MRT0: raw diffuse, NOT final color",
              "Private depth contour over native reference"]
    for i, (pixels, label) in enumerate(zip((native, raw_rgb, outline), labels)):
        im = Image.fromarray(pixels).resize((side, side), Image.Resampling.LANCZOS)
        card.paste(im, (i * side, header))
        draw.text((i * side + 10, 12), label, fill="white")
    draw.text((side + 10, 31), "Display: clamp [0,1] + sRGB; no game lighting/post", fill="white")
    draw.text((10, 43), f"{prefix}; eye {eye}; sequence {meta['sequence']}", fill="white")
    card.save(output / f"{prefix}-player-alignment.png")
    return result


def audit(root, output):
    output.mkdir(parents=True, exist_ok=True)
    samples = []
    for marker in sorted(root.glob("sample-*-complete.txt")):
        text = marker.read_text()
        assert "bundle_complete=1" in text, marker
        prefix = marker.name.removesuffix("-complete.txt")
        meta = dict(line.split("=", 1) for line in text.splitlines()
                    if "=" in line and not line.startswith((" ", "geometry=", "draw=")))
        result = {key: meta[key] for key in ("sequence", "real_eye", "accepted", "rejected")}
        result["planes"] = {}
        for name, value in meta.items():
            if not name.startswith(("player-", "reference-real-eye-", "same-stage-")):
                continue
            w, h, fmt, bpp = map(int, value.split(","))
            path = root / f"{prefix}-{name}.bin"
            assert path.stat().st_size == w * h * bpp, path
            raw = np.memmap(path, dtype=np.uint8, mode="r")
            stats = {"bytes": raw.size, "nonzero_bytes": int(np.count_nonzero(raw))}
            if name == "player-depth" and fmt == 44:
                # DXGI R24G8_TYPELESS, low 24 bits are UNORM depth.
                covered = (raw.view("<u4").reshape(h, w) & 0xffffff) != 0xffffff
                stats["nonfar_pixels_per_eye"] = [int(np.count_nonzero(part))
                                                  for part in np.hsplit(covered, 2)]
                im = Image.fromarray(covered.astype(np.uint8) * 255)
                im.thumbnail((1600, 800))
                im.save(output / f"{prefix}-private-depth-coverage.png")
            if name == "reference-real-eye-color" and fmt == 28:
                im = Image.fromarray(np.asarray(raw).reshape(h, w, 4)[..., :3])
                im.thumbnail((1000, 1000))
                im.save(output / f"{prefix}-native-reference.png")
            result["planes"][name] = stats
        result["layer_audit"] = (layer_audit(root, prefix, meta, output) if "player-depth" in meta
                                  else {"skipped": "No private depth captured"})
        result["same_stage_audit"] = same_stage_audit(root, prefix, meta, output)
        samples.append(result)
    assert samples, "No completed NativePlayer bundles"
    report = {"capture": str(root.resolve()), "samples": samples,
              "note": "Raw player MRTs are not final lit color; reference is the real eye only."}
    (output / "audit.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("capture", type=Path)
    ap.add_argument("output", type=Path)
    args = ap.parse_args()
    audit(args.capture, args.output)
