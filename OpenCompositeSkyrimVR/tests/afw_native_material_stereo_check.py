"""Same-time stereo consistency of a shading candidate, NOT a native-goal score.

Retained depth is diagnostic, not certified native equality. Nonzero omitted-eye
albedo selects a material region for analysis only (not a player ownership mask).
No target color is used to generate the gather, fill holes, or tune its mapping.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from afw_material_oracle_audit import load, decode
from afw_native_material_audit import clearance_report, stage_report, submitted_material_rect
from afw_material_stereo_audit import camera_constants, pixel_grid, correspondence, gather, scalar_stats
from afw_native_lighting_audit import lighting_report


def interior(mask, radius=3):
    padded = np.pad(mask, radius, constant_values=False)
    h, w = mask.shape
    return np.logical_and.reduce([padded[y:y+h, x:x+w]
                                  for y in range(2*radius+1) for x in range(2*radius+1)])


def analyze(path, output):
    meta, raw, layouts = load(path, allow_candidate=True, allow_lighting=True)
    if meta.get("candidate_player_materials") != "1":
        raise ValueError("Expected native-material candidate")
    source = int(meta["source_eye"]); target = 1-source
    evidence = clearance_report(meta, target)
    if not evidence["required_clear_values_verified"]:
        raise ValueError("No executed, initialized shading candidate")
    cb = camera_constants(meta, raw)
    size = tuple(map(int, meta["eye_dimensions"].split(","))); w, h = size
    depth = decode(raw["main-depth"], *layouts["main-depth"][:3])[..., 0]
    rects = [tuple(map(int, meta[f"eye{eye}-mrt3_rect"].split(","))) for eye in (0, 1)]
    crops = [depth[r[1]:r[3], r[0]:r[2]] for r in rects]
    uv = pixel_grid(rects[target], size, target)
    lighting = "lighting_capture_version" in meta
    checkpoints = ({"available": False, "stages": [], "lighting_contract": lighting_report(meta, raw, layouts)}
                   if lighting else stage_report(meta, layouts))
    stages = ("mrt0", "mrt3", "mrt6") if lighting else ("submitted", "mrt0", "mrt3", "mrt6", *checkpoints.get("stages", []))
    arrays = []
    for eye in (0, 1):
        entry = {}
        for suffix in stages:
            name = f"eye{eye}-{suffix}"
            stage_rect = (submitted_material_rect(meta, eye) if suffix == "submitted" else
                          tuple(map(int, meta[name+"_rect"].split(","))))
            if stage_rect != rects[eye]:
                raise ValueError("Stage crop domains differ")
            a = decode(raw[name], *layouts[name][:3])[..., :3]
            if suffix == "submitted" and int(meta[f"eye{eye}_submit_flags"]) & 1:
                a = a[::-1]
            entry[suffix] = a
        arrays.append(entry)
    selected = np.any(arrays[target]["mrt3"] != 0, axis=-1)
    inner = interior(selected)
    regions = {"nonzero_candidate_albedo": selected, "interior_3px": inner,
               "skin_material_interior_not_identity": inner & (arrays[target]["mrt6"][..., 0] > .5),
               "non_skin_material_interior_not_identity": inner & (arrays[target]["mrt6"][..., 0] <= .5)}
    report = {"sequence": int(meta["sequence"]), "source_eye": source, "target_eye": target,
              "same_eye_native_goal": False, "retained_depth_certified": False,
              "region_is_semantic_ownership": False, "clear_evidence": evidence,
              "stage_contract": checkpoints, "controls": []}
    final_depths = None if lighting else [decode(raw[f"eye{eye}-submitted-depth"], *layouts[f"eye{eye}-submitted-depth"][:3])[..., 0]
                                         for eye in (0, 1)]
    # A pre-SSS correspondence is not automatically a valid submitted-color
    # correspondence. Report a conservative depth-stable subset separately;
    # even this does not certify semantic identity or equality of shading time.
    depth_stable = None if lighting else [np.isfinite(z) & (np.abs(crop-z) <= 2/16777215)
                                          for crop, z in zip(crops, final_depths)]
    packed = np.concatenate([arrays[source][stage] for stage in stages] +
                            ([] if lighting else [depth_stable[source][..., None]]), axis=-1)
    controls = []
    for scale in (1, 0, -1):
        mapping = correspondence(uv, crops[target], depth[:, source*w:(source+1)*w], cb, size, target, scale)
        result, weight = gather(packed, crops[source], mapping, rects[source], size, source, cb, uv, target, scale, .01)
        valid = weight > 1e-5
        scores = {}; errors = {}
        for slot, stage in enumerate(stages):
            values = result[..., slot*3:slot*3+3]
            errors[stage] = np.abs(values-arrays[target][stage]).mean(axis=-1)
        for name, region in regions.items():
            keep = region & valid
            scores[name] = {"selected_pixels": int(region.sum()), "supported_pixels": int(keep.sum()),
                            "absolute_channel_mae_original_encoded_units": {
                                stage: scalar_stats(error[keep]) for stage, error in errors.items()}}
        report["controls"].append({"origin_scale": scale, "regions": scores})
        controls.append((scale, valid, errors))
        if scale == 1:
            if not lighting:
                keep = inner & valid & depth_stable[target] & (result[..., -1] >= 1-1e-6)
                report["submitted_depth_stable_subset"] = {
                    "depth_tolerance_d24_steps": 2, "semantic_correspondence_certified": False,
                    "pixels": int(keep.sum()), "submitted_channel_mae": scalar_stats(errors["submitted"][keep])}
            report["supported_interior_stage_means"] = {}
            for slot, stage in enumerate(stages):
                support = inner & valid
                a = arrays[target][stage][support]
                b = result[..., slot*3:slot*3+3][support]
                report["supported_interior_stage_means"][stage] = {
                    "candidate_rgb_mean": a.mean(axis=0).tolist() if a.size else None,
                    "source_gather_rgb_mean": b.mean(axis=0).tolist() if b.size else None}
            card = Image.new("RGB", (1230, 880), (20, 20, 20)); label = ImageDraw.Draw(card)
            label.text((8, 5), "CANDIDATE STEREO CONSISTENCY / NOT native-goal equality or generated AFW", fill="white")
            albedo_slot = stages.index("mrt3")*3
            panels = [(arrays[target][stages[0]], "Omitted-eye pre-SSS lit color" if lighting else "Omitted-eye captured submitted color", False),
                      (result[..., :3], "Same-time other-eye gather (diagnostic)", True),
                      (np.abs(result[..., :3]-arrays[target][stages[0]])*8, "Difference x8, supported material only", True),
                      (arrays[target]["mrt3"], "Omitted-eye native material candidate", False),
                      (result[..., albedo_slot:albedo_slot+3], "Other-eye albedo gather (diagnostic)", True),
                      (np.repeat((valid & selected)[..., None], 3, -1), "Supported nonzero-albedo region, NOT identity", False)]
            for i, (a, title, masked) in enumerate(panels):
                rgb = np.nan_to_num(a.astype(float)).copy()
                if masked: rgb[~(valid & selected)] = [.35, 0, .35]
                pic = Image.fromarray(np.rint(np.clip(rgb, 0, 1)*255).astype(np.uint8)); pic.thumbnail((400, 400))
                x, y = i%3*410+5, i//3*425+28
                label.text((x, y), title, fill="white"); card.paste(pic, (x, y+18))
            card.save(output/(path.stem+"-stereo-consistency.png"))
            if checkpoints["available"]:
                shown = ["mrt0", *checkpoints["stages"], "submitted"]
                card = Image.new("RGB", (1240, 355*len(shown)+35), (20, 20, 20)); label = ImageDraw.Draw(card)
                label.text((8, 5), f"ORIGINAL STAGE SNAPSHOTS / real eye {source}, omitted eye {target} / NOT native-goal equality", fill="white")
                for row, stage in enumerate(shown):
                    slot = stages.index(stage); other = result[..., slot*3:slot*3+3]
                    panels = [(arrays[target][stage], f"{stage}: omitted-eye candidate", False),
                              (other, "Same-stage other-eye gather", True),
                              (np.abs(other-arrays[target][stage])*8, "Absolute difference x8 (supported region)", True)]
                    for col, (a, title, masked) in enumerate(panels):
                        rgb = np.nan_to_num(a).copy()
                        if masked: rgb[~(selected & valid)] = [.35, 0, .35]
                        pic = Image.fromarray(np.rint(np.clip(rgb, 0, 1)*255).astype(np.uint8)); pic.thumbnail((335, 335))
                        x, y = col*410+5, row*355+30
                        label.text((x, y), title, fill="white"); card.paste(pic, (x, y+16))
                card.save(output/(path.stem+"-stage-consistency.png"))
    common = inner & np.logical_and.reduce([entry[1] for entry in controls])
    report["common_interior_controls"] = [{"origin_scale": scale, "pixels": int(common.sum()),
        "errors": {stage: scalar_stats(error[common]) for stage, error in errors.items()}}
        for scale, valid, errors in controls]
    # Main and submitted depth are different stages; disagreement is recorded,
    # not silently repaired or called native depth equality.
    if not lighting:
        report["material_to_submit_depth_absolute_on_selected"] = scalar_stats(np.abs(crops[target]-final_depths[target])[selected])
    return report


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("capture", type=Path); p.add_argument("--output", type=Path, required=True)
    a = p.parse_args(); a.output.mkdir(parents=True, exist_ok=True)
    reports = [analyze(path, a.output) for path in sorted(a.capture.glob("sample-*.txt"))]
    (a.output/"stereo-consistency.json").write_text(json.dumps(reports, indent=2)+"\n")
    for r in reports:
        print(r["sequence"], json.dumps(r["controls"][0]["regions"]["interior_3px"]))
