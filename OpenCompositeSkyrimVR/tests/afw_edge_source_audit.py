"""Trace full-eye edge sources using an AFWEdgeReplay --diagnose result.

This separates validated history, current-eye gather, stereo scatter and the
last spatial fill. It does not identify bloom or score image quality. The
projection diagnostic is full precision; fallback donor UV is reconstructed
from the recorded half-float motion and is therefore approximate.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

import numpy as np
from PIL import Image

LABELS = ("spatial_fill_or_unresolved", "validated_history", "current_eye_gather",
          "stereo_scatter", "native_hands")
PALETTE = np.array(((240, 180, 40), (55, 140, 235), (220, 75, 170),
                    (135, 70, 230), (40, 210, 110)), dtype="u1")
FORMATS = {2: ("<f4", 4), 28: ("u1", 4), 34: ("<f2", 2),
           41: ("<f4", 1), 62: ("u1", 1)}


def plane(path, fmt):
    with path.open("rb") as f:
        magic, version, size, w, h, actual, bpp, row = struct.unpack("<8s7I", f.read(36))
    dtype, channels = FORMATS[fmt]
    if (magic != b"AFWTEX1\0" or version != 1 or size != 36 or actual != fmt
            or not (0 < w <= 16384 and 0 < h <= 16384)
            or bpp != np.dtype(dtype).itemsize * channels or row != w * bpp
            or path.stat().st_size != 36 + row * h):
        raise ValueError(f"Invalid plane: {path}")
    return np.memmap(path, dtype=dtype, mode="r", offset=36, shape=(h, w, channels))


def inspect(sample, replay, output):
    sample, replay, output = map(Path, (sample, replay, output))
    output.mkdir(parents=True, exist_ok=True)
    a = plane(replay / "audit-a.afw", 2)
    b = plane(replay / "audit-b.afw", 2)
    history = plane(replay / "after-history.afw", 28)
    stereo = plane(replay / "after-stereo.afw", 28)
    final = plane(replay / "after-native-hands.afw", 28)
    mask = plane(sample / "target-mask.afw", 62)[..., 0]
    d = plane(sample / "target-depth.afw", 41)[..., 0]
    native = plane(sample / "target-color.afw", 28)
    native_mv = plane(sample / "target-motion.afw", 34)
    output_mv = plane(replay / "output-motion.afw", 34)
    h, w = history.shape[:2]
    if any(p.shape[:2] != (h, w) for p in
           (a, b, stereo, final, mask, d, native, native_mv, output_mv)):
        raise ValueError("Source/replay grid mismatch")
    if not np.isin(a, (0, 1)).all():
        raise ValueError("Expected boolean route diagnostics")
    valid, current, moved = (a[..., i] > .5 for i in range(3))
    gathered = current & (~valid | (moved & (d < 1)))
    accepted = history[..., 3] == 255
    if not np.array_equal(accepted, valid | current):
        raise ValueError("Diagnostics do not reproduce history-pass acceptance")
    if not np.array_equal(history[accepted], stereo[accepted]):
        raise ValueError("Stereo overwrote accepted history/gather")
    hands = (mask == 255) & np.isfinite(d) & (d >= 0) & (d < 1)
    hands &= np.isfinite(native_mv).all(-1)
    keep = (stereo[..., 3] == 255) & ~hands
    if not np.array_equal(stereo[keep], final[keep]):
        raise ValueError("Native pass overwrote previously accepted world")
    if not np.array_equal(native[..., :3][hands], final[..., :3][hands]):
        raise ValueError("Native hand RGB mismatch")
    route = np.zeros((h, w), dtype="u1")
    route[valid] = 1
    route[gathered] = 2
    route[~accepted & (stereo[..., 3] == 255)] = 3
    route[hands] = 4
    yy, xx = np.indices((h, w), dtype="f4")
    # This UV describes history/fallback only, never current-eye or hand donors.
    fallback_u = (xx + .5) / w + output_mv[..., 0].astype("f4")
    fallback_v = (yy + .5) / h + output_mv[..., 1].astype("f4")
    history_edge = np.minimum.reduce((b[..., 0] * w - .5,
        (1 - b[..., 0]) * w - .5, b[..., 1] * h - .5,
        (1 - b[..., 1]) * h - .5))
    fallback_edge = np.minimum.reduce((fallback_u * w - .5,
        (1 - fallback_u) * w - .5, fallback_v * h - .5,
        (1 - fallback_v) * h - .5))
    def region_stats(region):
        r = route[region]
        return dict(pixels=int(region.sum()), routes={name: int((r == i).sum())
            for i, name in enumerate(LABELS)},
            history_donor_within_2px_border=int((region & (route == 1) & (history_edge <= 2)).sum()),
            approximate_fill_donor_within_2px_border=int((region & (route == 0) & (fallback_edge <= 2)).sum()))
    report = dict(sample=str(sample), replay=str(replay), regions={},
        limits="Routing evidence, not quality or bloom identification. Spatial-fill black pixels may be unresolved. Fallback UV has half-float quantization. Target world color is not a native oracle.")
    for name, region in (("full", np.ones((h, w), bool)),
                         ("lower_left_10pct", (yy >= h/2) & (xx < w*.1)),
                         ("lower_right_10pct", (yy >= h/2) & (xx >= w*.9))):
        report["regions"][name] = region_stats(region)
    report["source_hashes"] = {name: hashlib.sha256((sample / name).read_bytes()).hexdigest()
        for name in ("warp-shader.bin", "warp-constants.bin", "frame-facts.bin")}
    Image.fromarray(PALETTE[route]).save(output / "routes.png")
    # Gold: spatial fill; blue: history; magenta: gather; purple: scatter;
    # green: current native hands. A separate map locates transported edge taps.
    edges = np.zeros((h, w, 3), dtype="u1")
    edges[(route == 1) & (history_edge <= 2)] = (55, 140, 235)
    edges[(route == 0) & (fallback_edge <= 2)] = (240, 180, 40)
    Image.fromarray(edges).save(output / "history-border-donors.png")
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return report


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("sample", type=Path)
    p.add_argument("replay", type=Path)
    p.add_argument("output", type=Path)
    args = p.parse_args()
    print(json.dumps(inspect(args.sample, args.replay, args.output)["regions"]))
