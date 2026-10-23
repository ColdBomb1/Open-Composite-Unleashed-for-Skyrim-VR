"""Audit capture-only player coverage; native color is NOT present in this probe.

Creates a nearest-neighbor mask contact sheet, preserving both render-target
halves. Empty coverage in the AFW-skipped eye is reported, not called an error.
"""
import argparse
import csv
import json
from collections import Counter
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw


def audit(directory: Path):
    results = []
    tiles = []
    active_tiles = []
    for path in sorted(directory.glob("sample-*.pgm")):
        metadata = dict(line.split("=", 1) for line in
                        path.with_suffix(".txt").read_text().splitlines() if "=" in line)
        with Image.open(path) as image:
            pixels = np.array(image)
            thumb = image.resize((1024, 512), Image.Resampling.NEAREST).convert("RGB")
        height, width = pixels.shape
        assert width == int(metadata["width"]) and height == int(metadata["height"])
        assert width % 2 == 0
        assert set(np.unique(pixels)).issubset({0, 255}), "Expected a binary ownership mask"
        with path.with_name(path.stem + "-targets.csv").open(newline="") as stream:
            draws = [row for row in csv.DictReader(stream) if row["stage"] == "draw"]
        counts = Counter((row["depth_enabled"], row["depth_write"],
                          row["depth_function"]) for row in draws)
        halves = []
        for eye in range(2):
            covered = pixels[:, eye * width // 2:(eye + 1) * width // 2] != 0
            yy, xx = np.nonzero(covered)
            halves.append({
                "eye": eye, "covered_pixels": int(len(xx)),
                "coverage_percent": float(100 * covered.mean()),
                "bbox_xyxy_exclusive": [int(xx.min()), int(yy.min()),
                                        int(xx.max()) + 1, int(yy.max()) + 1] if len(xx) else None,
            })
        result = {
            "sample": path.stem, "sequence": int(metadata["sequence"]),
            "render_eye": int(metadata["render_eye"]),
            "accepted_draws": int(metadata["accepted_draws"]),
            "unsupported_draws": int(metadata["unsupported_draws"]),
            "observed_player_draws": len(draws),
            "all_observations_use_main_depth": all(row["depth"] == row["main_depth"] for row in draws),
            "depth_state_counts": [{"enable": int(key[0]), "write": int(key[1]),
                                    "function": int(key[2]), "draws": value}
                                   for key, value in sorted(counts.items())],
            "eyes": halves,
        }
        results.append(result)
        active = result["render_eye"]
        assert active in (0, 1)
        active_tile = Image.new("RGB", (512, 544), (24, 24, 24))
        active_tile.paste(thumb.crop((active * 512, 0, (active + 1) * 512, 512)), (0, 32))
        ImageDraw.Draw(active_tile).text((12, 10),
            f'{path.stem} | {"left" if active == 0 else "right"} rendered eye | {halves[active]["coverage_percent"]:.2f}%', fill="white")
        active_tiles.append(active_tile)
        tile = Image.new("RGB", (1024, 558), (24, 24, 24))
        tile.paste(thumb, (0, 46))
        draw = ImageDraw.Draw(tile)
        draw.text((12, 7), f'{path.stem} | sequence {result["sequence"]} | render eye {result["render_eye"]}', fill="white")
        for eye in range(2):
            draw.text((12 + eye * 512, 26),
                      f'{"Left" if eye == 0 else "Right"}: {halves[eye]["coverage_percent"]:.3f}% coverage', fill="white")
        draw.line((512, 46, 512, 557), fill=(80, 110, 140))
        tiles.append(tile)
    if not tiles:
        raise ValueError("No mask PGMs found")
    sheet = Image.new("RGB", (1024, len(tiles) * 558))
    for i, tile in enumerate(tiles):
        sheet.paste(tile, (0, i * 558))
    sheet.save(directory / "mask-contact-sheet.png")
    active_sheet = Image.new("RGB", (512 * len(active_tiles), 544))
    for i, tile in enumerate(active_tiles):
        active_sheet.paste(tile, (512 * i, 0))
    active_sheet.save(directory / "rendered-eye-masks.png")
    report = {"note": "Draw coverage only; not validated against native color or final depth", "samples": results}
    (directory / "mask-audit.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    print(json.dumps(audit(args.directory), indent=2))
