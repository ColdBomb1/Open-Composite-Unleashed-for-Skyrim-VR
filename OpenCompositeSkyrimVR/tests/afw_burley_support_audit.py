"""Conditional Burley sample-dependency audit, not final shading or player identity.

Matches the installed source's PCG, profile and pixel-address calculations with
float32 arithmetic. The capture label does not prove BURLEY compiled defines;
results apply to this variant only. A two-pixel neighborhood guards CPU/GPU
rounding in sample addressing. Cropped-out support remains explicitly unknown.
"""
import argparse
from collections import deque
import json
from pathlib import Path

import numpy as np

from afw_material_oracle_audit import load, decode


def pcg3d(v):
    v = np.array(v, dtype=np.uint32, copy=True)
    v = v * np.uint32(1664525) + np.uint32(1013904223)
    for shift in (False, True):
        if shift:
            v ^= v >> np.uint32(16)
        v[..., 0] += v[..., 1] * v[..., 2]
        v[..., 1] += v[..., 2] * v[..., 0]
        v[..., 2] += v[..., 0] * v[..., 1]
    return v


def components(mask):
    """Four-connected material components, explicitly NOT semantic ownership."""
    h, w = mask.shape
    labels = np.zeros((h, w), dtype=np.int32)
    items = []
    for seed_y, seed_x in zip(*np.nonzero(mask)):
        if labels[seed_y, seed_x]:
            continue
        label = len(items)+1
        queue = deque([(int(seed_y), int(seed_x))])
        labels[seed_y, seed_x] = label
        count = 0
        xmin = xmax = int(seed_x)
        ymin = ymax = int(seed_y)
        while queue:
            y, x = queue.popleft()
            count += 1
            xmin, xmax = min(xmin, x), max(xmax, x)
            ymin, ymax = min(ymin, y), max(ymax, y)
            for yy, xx in ((y-1, x), (y+1, x), (y, x-1), (y, x+1)):
                if 0 <= yy < h and 0 <= xx < w and mask[yy, xx] and not labels[yy, xx]:
                    labels[yy, xx] = label
                    queue.append((yy, xx))
        items.append({"id": label, "pixels": count, "crop_bounds": [xmin, ymin, xmax+1, ymax+1]})
    return labels, items


def constants(meta, raw, slot, count):
    start, length = map(int, meta[f"cs-b{slot}_range"].split(","))
    if length*4 < count or start*16+count*4 > len(raw[f"cs-b{slot}"]):
        raise ValueError("Insufficient constant range")
    return np.frombuffer(raw[f"cs-b{slot}"], "<f4", count, start*16).copy()


def sample_addresses(xy, depth, albedo_alpha, amount, profiles, fovy, samples,
                     camera, dimensions, frame, eye):
    """Yield original shader global integer sample addresses without crop clamp."""
    xy = np.asarray(xy, dtype=np.uint32)
    center_depth = camera[3] / (-depth*camera[2]+camera[0])
    uv = (xy.astype(np.float32)+np.float32(.5)) / dimensions
    scale = np.float32(1.428*.1*.5) / np.tan(np.float32(.5)*np.deg2rad(fovy)) / center_depth
    dmfp = profiles * amount
    d = dmfp / (np.float32(3.5)+np.float32(100)*np.abs(albedo_alpha-np.float32(.33))**4)
    center_radius = np.float32(.5)*(1/dimensions[0]+1/dimensions[1])/scale
    cdf = 1-np.float32(.25)*np.exp(-center_radius/d)-np.float32(.75)*np.exp(-center_radius/(3*d))
    initial = np.column_stack((xy, np.full(len(xy), frame, dtype=np.uint32)))
    seed_start = pcg3d(initial)[:, 0]
    for i in range(samples):
        seed = np.column_stack((xy, seed_start+np.uint32(i)))
        rand = pcg3d(seed)[:, :2].astype(np.float32) / np.float32(4294967296.)
        r = cdf + rand[:, 0]*(1-cdf)
        with np.errstate(divide="ignore", invalid="ignore"):
            radius = np.maximum(d*((np.float32(2)-np.float32(2.5715))*r-2)*np.log(1-r), np.float32(1e-5))
        theta = rand[:, 1]*np.float32(2*np.pi)
        offset = (scale*radius)[:, None]*np.stack((np.cos(theta), np.sin(theta)), -1)
        sampled = uv+offset
        finite = np.isfinite(sampled).all(axis=-1)
        # Match current source eye clamp; do not call a cross-eye edge valid.
        sampled[:, 0] = np.clip(sampled[:, 0], eye*.5, (eye+1)*.5)
        sampled[:, 1] = np.clip(sampled[:, 1], 0, 1)
        address = np.floor(np.nan_to_num(sampled, nan=-1)*dimensions).astype(np.int64)
        yield address, finite, np.linalg.norm(offset*dimensions, axis=-1)


def analyze(path, output=None):
    meta, raw, layouts = load(path)
    sss = constants(meta, raw, 1, 188)
    shared = constants(meta, raw, 5, 132)
    camera, dimensions = shared[120:124], shared[124:126]
    frame = int(shared[129:130].view("<u4")[0])
    samples = int(sss[177:178].view("<u4")[0])
    width, height = map(int, meta["eye_dimensions"].split(","))
    if not np.array_equal(dimensions, [width*2, height]) or not 1 <= samples <= 128:
        raise ValueError("Installed-source constants do not match expected grid/sample count")
    if not np.isfinite(sss).all() or not 10 < sss[176] < 170 or not 0 < sss[187] < 100:
        raise ValueError("Unexpected SSS profile layout")
    result = {"sequence": int(meta["sequence"]), "frame_seed": frame, "samples_per_pixel": samples,
              "fovy": float(sss[176]), "human_mean_free_path": sss[184:188].tolist(), "eyes": []}
    for eye in (0, 1):
        def plane(suffix):
            name = f"eye{eye}-{suffix}"
            return decode(raw[name], *layouts[name][:3]).astype(np.float32)
        masks, depth, albedo = plane("mrt6"), plane("sss-depth")[..., 0], plane("mrt3")
        human = (masks[..., 0] > 1e-5) & (masks[..., 1] > .5)
        labels, items = components(human)
        largest = [c for c in items if c["pixels"] >= 4096]
        selected = np.isin(labels, [c["id"] for c in largest])
        yy, xx = np.nonzero(selected)
        rect = np.array(list(map(int, meta[f"eye{eye}-mrt3_rect"].split(","))))
        xy = np.stack((xx+rect[0], yy+rect[1]), -1)
        source_label = labels[yy, xx]
        unknown = np.zeros(len(xx), dtype=bool)
        different_sss = np.zeros(len(xx), dtype=bool)
        max_radius = np.zeros(len(xx), dtype=np.float32)
        nearest_nonfinite_count = 0
        for address, finite, radius in sample_addresses(xy, depth[yy, xx], albedo[yy, xx, 3],
                np.clip(masks[yy, xx, 0], 0, 1), np.full(len(xx), sss[187], dtype=np.float32),
                sss[176], samples, camera, dimensions, frame, eye):
            max_radius = np.maximum(max_radius, np.nan_to_num(radius, nan=np.inf))
            nearest_nonfinite_count += int((~finite).sum())
            local = address-rect[:2]
            # Conservative 5x5 neighborhood around each CPU-predicted texel.
            # Outside the captured crop is UNKNOWN, never an assumed zero mask.
            supported = finite & (local >= 2).all(axis=-1) & (local < [depth.shape[1]-2, depth.shape[0]-2]).all(axis=-1)
            unknown |= ~supported
            for dx in range(-2, 3):
                for dy in range(-2, 3):
                    sx = np.clip(local[:, 0]+dx, 0, depth.shape[1]-1)
                    sy = np.clip(local[:, 1]+dy, 0, depth.shape[0]-1)
                    different_sss |= supported & (masks[sy, sx, 0] > 1e-5) & (labels[sy, sx] != source_label)
        eye_report = {"eye": eye, "human_material_pixels_not_player_identity": int(human.sum()),
                      "large_components": [], "nonfinite_sample_addresses": nearest_nonfinite_count}
        for component in largest:
            subset = source_label == component["id"]
            component.update({"unknown_outside_crop_support": int((subset & unknown).sum()),
                "possible_other_sss_component_support": int((subset & different_sss).sum()),
                "same_component_or_zero_mask_only": int((subset & ~unknown & ~different_sss).sum()),
                "max_sample_radius_px_p50_p99_max": np.percentile(max_radius[subset], [50, 99, 100]).tolist()})
            eye_report["large_components"].append(component)
        if output is not None:
            # Analysis-derived masks for a STANDALONE ablation, never a runtime
            # player-mask producer. Certify no dependencies outside this crop.
            certified = np.zeros(depth.shape, dtype=np.uint8)
            certified[yy, xx] = (~unknown & ~different_sss).astype(np.uint8)
            (output/f"{path.stem}-eye{eye}-selected.u8").write_bytes(selected.astype(np.uint8).tobytes())
            (output/f"{path.stem}-eye{eye}-certified.u8").write_bytes(certified.tobytes())
        result["eyes"].append(eye_report)
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    result = {"variant_assumption": "installed-source BURLEY, VR; compiled defines not captured",
              "final_shading_reproduced": False, "player_ownership_proven": False,
              "samples": [analyze(p, args.output) for p in sorted(args.capture.glob("sample-*.txt"))]}
    (args.output/"burley-support.json").write_text(json.dumps(result, indent=2)+"\n")
    print(json.dumps(result, indent=2))
