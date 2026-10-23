"""Inspect raw MaterialBoundary depth without pretending it is native truth."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw


def audit(root: Path, output: Path):
    output.mkdir(parents=True, exist_ok=True)
    report = {"capture": str(root), "native_oracle_available": False, "samples": []}
    for meta_path in sorted(root.glob("sample-*.txt")):
        meta = dict(line.split("=", 1) for line in meta_path.read_text().splitlines() if "=" in line)
        w, h, fmt = map(int, meta["depth_layout"].split(","))
        if w % 2 or fmt not in (44, 45, 39, 40):
            raise ValueError(f"Unsupported layout: {w},{h},{fmt}")
        raw_path = meta_path.with_name(meta_path.stem + "-depth.bin")
        if raw_path.stat().st_size != w * h * 4:
            raise ValueError("Depth plane size mismatch")
        if fmt in (44, 45):
            raw = np.memmap(raw_path, "<u4", "r", shape=(h, w)) & 0xFFFFFF
            z = raw.astype(np.float64) / 0xFFFFFF
        else:
            z = np.memmap(raw_path, "<f4", "r", shape=(h, w)).astype(np.float64)
        finite = np.isfinite(z) & (z >= 0) & (z <= 1)
        drawn = finite & (z < 1)
        item = {"sequence": int(meta["sequence"]), "world_eye": int(meta["world_eye"]),
                "depth_calls_in_sample": int(meta["depth_issued_end"]) - int(meta["depth_issued_begin"]),
                "eyes": []}
        # Shared scale for both eyes: visualization only, no scene distance or
        # reprojection inferred without the captured projection matrices.
        shade = -np.log10(np.maximum(1 - z, 1 / 0xFFFFFF))
        limits = np.percentile(shade[drawn], (1, 99)) if drawn.any() else (0, 1)
        shade = np.clip((shade - limits[0]) / max(limits[1] - limits[0], 1e-6), 0, 1)
        pixels = np.repeat((40 + 215 * (1 - shade))[..., None], 3, axis=-1).astype(np.uint8)
        pixels[~drawn] = (30, 5, 45)
        card = Image.new("RGB", (1400, 760), (20, 20, 20))
        draw = ImageDraw.Draw(card)
        for eye in (0, 1):
            part = slice(eye * (w // 2), (eye + 1) * (w // 2))
            valid, coverage, values = finite[:, part], drawn[:, part], z[:, part]
            item["eyes"].append({"eye": eye, "world_rendered": eye == item["world_eye"],
                "pixels": int(values.size), "nonclear_pixels": int(coverage.sum()),
                "nonclear_fraction": float(coverage.mean()), "invalid_pixels": int((~valid).sum()),
                "device_depth_quantiles": np.percentile(values[coverage], (0, 1, 50, 99, 100)).tolist()
                    if coverage.any() else []})
            card.paste(Image.fromarray(pixels[:, part]).resize((700, 700)), (eye * 700, 60))
            role = "world-rendered eye" if eye == item["world_eye"] else "depth-retained eye"
            draw.text((eye * 700 + 10, 10), f"{meta_path.stem} / eye {eye}: {role}", fill="white")
        draw.text((10, 32), "Raw depth diagnostic: purple = clear/invalid; shared nonlinear scale; NOT native truth or final warp", fill="white")
        card.save(output / (meta_path.stem + "-depth.png"))
        report["samples"].append(item)
    (output / "audit.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(audit(args.capture, args.output), indent=2))
