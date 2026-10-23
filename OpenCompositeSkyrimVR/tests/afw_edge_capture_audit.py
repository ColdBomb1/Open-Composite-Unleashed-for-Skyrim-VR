"""Inspect full-eye V63 provenance without changing or scoring rendered quality.

Stage alphas describe coverage. CSMain can use history OR current-eye gather;
an accepted black pixel is not necessarily an unresolved hole. UI uses the
game's premultiplied color + world * transmittance convention, not 1-alpha.
"""
import argparse
import json
import struct
from pathlib import Path

import numpy as np
from PIL import Image

from afw_hand_trail_audit import PLANES, load, need, quantize
from afw_world_stage_audit import capture_contract

EDGE_PLANES = PLANES | {"history-motion", "history-camera-motion", "rendered-eye-output", "current-ui", "after-ui"}
STAGES = ("after-history", "after-stereo", "after-native-hands", "after-ui")


def inspect(sample, images=None):
    sample = Path(sample)
    fields, layouts, p, crop = load(sample, full_eye=True)
    need(set(p) == EDGE_PLANES, "missing edge provenance planes")
    contract = capture_contract(sample, fields, layouts)
    need((sample / "ui-complete.bin").read_bytes() == struct.pack("<I", 1), "UI did not complete")
    for name in ("current-ui", "after-ui", "rendered-eye-output"):
        need(layouts[name]["format"] == 28, "UI/output must be RGBA8_UNORM")
    for name in ("history-motion", "history-camera-motion"):
        need(p[name].shape[-1] == 2, "motion channel mismatch")
    need(all(np.isfinite(a).all() for a in p.values()), "nonfinite capture values")
    world, ui, final = (p[n] for n in ("after-native-hands", "current-ui", "after-ui"))
    expected = quantize(ui + world * ui[..., 3:4], 28)
    # Allow one storage unit for CPU/GPU multiply rounding, not spatial error.
    mismatch = (np.abs(final - expected) > 1.01/255).any(-1)
    sky = p["target-depth"][..., 0] == 1
    result = dict(schema=1, sample=fields["sample"], eye=int(fields["eye"]),
                  generation=int(fields["generation"]), grid=list(crop[2:]), contract=contract,
                  ui_mismatch_pixels=int(mismatch.sum()), stages={}, inputs={},
                  limits="Capture copies perturb timing. No native-world oracle or quality score. Black accepted color can originate in an input; coverage alone does not prove its cause.")
    for name in STAGES:
        a = p[name]
        black = (a[..., :3] == 0).all(-1)
        result["stages"][name] = dict(black_sky_pixels=int((black & sky).sum()),
            accepted_black_sky_pixels=int((black & sky & (a[..., 3] > .5)).sum()),
            unknown_sky_pixels=int((sky & (a[..., 3] < .5)).sum()),
            lower_half_column_mean_rgb=a[a.shape[0]//2:, :, :3].mean((0, 2)).tolist())
    for prefix in ("history", "other", "target"):
        a, z = p[prefix+"-color"], p[prefix+"-depth"][..., 0]
        result["inputs"][prefix] = dict(black_clear_depth_pixels=int(((a[..., :3] == 0).all(-1) & (z == 1)).sum()),
            lower_half_column_mean_rgb=a[a.shape[0]//2:, :, :3].mean((0, 2)).tolist())
    result["ui_changed_rgb_pixels"] = int((final[..., :3] != world[..., :3]).any(-1).sum())
    if images is not None:
        images=Path(images);images.mkdir(parents=True,exist_ok=True)
        for name in (*STAGES, "history-color", "other-color", "target-color", "current-ui", "rendered-eye-output"):
            # Display RGB even when internal coverage alpha is zero; preserve
            # the original .afw files for exact alpha and raw-data analysis.
            rgb=np.rint(np.clip(p[name][..., :3],0,1)*255).astype("u1")
            Image.fromarray(rgb).save(images/(name+".png"))
        for name in STAGES[:3]:
            Image.fromarray(np.rint(p[name][...,3]*255).astype("u1")).save(images/(name+"-coverage.png"))
    return result


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sample",type=Path);parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--images",type=Path)
    args=parser.parse_args()
    args.output.write_text(json.dumps(inspect(args.sample,args.images),indent=2)+"\n",encoding="utf-8")
