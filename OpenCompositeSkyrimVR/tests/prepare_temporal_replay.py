"""Prepare a consecutive native-eye capture for the production-wrapper GPU replay.

This checks history accumulation with captured color/depth/motion at native AA
resolution. It does not reconstruct an opaque pre-capture SDK history, and the
captured motion may already contain the capture build's camera/actor processing.
Only nonjittered captures are accepted here; jittered integration is tested with
an analytic signal by OCUTemporalGpuTest.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import numpy as np

def header(path):
    with path.open("rb") as f:
        magic,version,size,w,h,fmt,bpp,pitch=struct.unpack("<8s7I",f.read(36))
    if (magic,version,size)!=(b"AFWTEX1\0",1,36) or bpp!=4 or pitch!=w*4:
        raise ValueError(f"Unsupported texture header: {path}")
    if path.stat().st_size!=size+pitch*h:
        raise ValueError(f"Incomplete texture: {path}")
    return w,h,fmt

def prepare(source,output,prefix_frames=None):
    manifest=json.loads((source/"sequence_manifest.json").read_text())
    if not manifest.get("complete") or manifest.get("opaqueUpscalerInitialHistoryCaptured"):
        raise ValueError("Expected complete capture without opaque initial SDK history")
    output.mkdir(parents=True,exist_ok=True)
    lines=[];provenance=[];last=None
    selected=manifest["frames"][:prefix_frames] if prefix_frames else manifest["frames"]
    if len(selected)<2: raise ValueError("At least two complete frames are required")
    for frame,item in enumerate(selected):
        folder=source/item["folder"]
        metadata=folder/"manifest.json"
        d=json.loads(metadata.read_text())
        generation=d["targetGeneration"]
        if last is not None and generation!=last+1:
            raise ValueError("Nonconsecutive captured generations")
        last=generation
        for role,index,eye in [("native_target",1,d["outputEye"]),("current_other_eye",2,d["currentOtherEye"])]:
            jitter=d["nativeTargetJitterPixels" if index==1 else "currentOtherEyeJitterPixels"]
            if any(j!=0 for j in jitter):
                raise ValueError("This replay expects nonjittered native captures; use analytic jitter tests")
            files=[folder/(role+suffix+".afwtex") for suffix in ("_color","_depth","_motion_vectors")]
            descriptions=[header(p) for p in files]
            w,h,fmt=descriptions[0]
            if descriptions!=[(w,h,28),(w,h,41),(w,h,34)]:
                raise ValueError(f"Input dimensions/formats do not match: {descriptions}")
            cam=d["rendererCameras"][index]
            v=np.array(cam["view"]).reshape(4,4)
            vp=np.array(cam["currentVP"]).reshape(4,4)
            p=np.linalg.inv(v)@vp # recorded row-vector matrices
            a,b=p[2,2],p[3,2]
            near,far=-b/a,b/(1-a)
            fov=2*math.atan(1/p[1,1])
            if not (0<near<far and 0<fov<math.pi):
                raise ValueError("Invalid recorded camera")
            dt=(d["nativeTargetDisplayTime"]-d["sourceDisplayTime"])/1e6
            if not (0<dt<1000):
                raise ValueError("Invalid recorded frame interval")
            fields=[frame,eye,w,h,near,far,fov,dt,0,0]
            quoted=['"'+str(p.resolve()).replace("\\","/")+'"' for p in files]
            lines.append(" ".join(map(str,fields))+" "+" ".join(quoted))
            provenance.append({"frame":frame,"eye":eye,"generation":generation,"metadata":str(metadata.resolve()),
                "metadata_sha256":hashlib.sha256(metadata.read_bytes()).hexdigest(),
                "files":[str(p.resolve()) for p in files],"near":near,"far":far,"fovY":fov})
    (output/"jobs.txt").write_text("\n".join(lines)+"\n",encoding="utf-8")
    (output/"provenance.json").write_text(json.dumps({
        "mode":"native-AA; fresh reset; captured processed motion; no original SDK history",
        "source":str(source.resolve()),"selected_frames":len(selected),"recorded_frames":len(manifest["frames"]),"jobs":provenance},indent=2),encoding="utf-8")
    print(f"Prepared {len(lines)} eye evaluations from {len(selected)} consecutive frames")

if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("source",type=Path)
    p.add_argument("output",type=Path)
    p.add_argument("--prefix-frames",type=int,help="Explicitly use an intact prefix of a partially archived capture")
    a=p.parse_args()
    prepare(a.source,a.output,a.prefix_frames)
