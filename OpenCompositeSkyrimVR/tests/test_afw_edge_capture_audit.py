import struct
import tempfile
import unittest
from pathlib import Path
import numpy as np
from afw_hand_trail_audit import HEADER, load
from afw_edge_capture_audit import EDGE_PLANES, inspect


class EdgeAuditTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.root=Path(self.tmp.name)
        self.eye=1;self.width=5;self.height=3;self.wrong_origin=False
        self.arrays={};self.formats={}
        for name in EDGE_PLANES:
            if "mask" in name: a=np.zeros((3,5,1),"u1");fmt=62
            elif "depth" in name: a=np.ones((3,5,1),"<f4");fmt=41
            elif "motion" in name: a=np.zeros((3,5,2),"<f2");fmt=34
            else:
                a=np.full((3,5,4),80,"u1");a[...,3]=255;fmt=28
            self.arrays[name]=a;self.formats[name]=fmt
        self.arrays["current-ui"][...,:3]=0
        self.arrays["current-ui"][1,2]=[20,10,0,128]
        self.arrays["after-ui"][1,2]=[60,50,40,255]
        cb=np.zeros(128,"<f4");cb[16:18]=(5,3);cb[126:128]=1
        stereo=cb.copy();stereo[31]=1
        self.blobs={"frame-facts":struct.pack("<9Q",1,100,101,1,1,0,1,1000,2000),
                    "warp-constants":cb.tobytes(),"stereo-constants":stereo.tobytes(),
                    "warp-shader":b"synthetic", "stereo-shader":b"synthetic"}
        for flag in ("ui-complete","stereo-dispatched","pipeline-complete"):
            self.blobs[flag]=struct.pack("<I",1)
        self.metadata=b"capture_profile=passive_edges\ncrop=full_eye\nruntime=native_hands_v11\nreference=NOT_full_native_goal\n"
        self.write()

    def tearDown(self):self.tmp.cleanup()

    def write(self):
        total=len(self.metadata)+sum(map(len,self.blobs.values()));lines=[]
        for name,a in self.arrays.items():
            bpp=a.shape[-1]*a.dtype.itemsize;raw=a.tobytes();total+=len(raw);fmt=self.formats[name]
            (self.root/(name+".afw")).write_bytes(HEADER.pack(b"AFWTEX1\0",1,36,5,3,fmt,bpp,5*bpp)+raw)
            sw,ox=(10,5) if name=="current-ui" else (5,0)
            if self.wrong_origin and name=="current-ui":ox=0
            lines.append(f"plane={name} x=0 y=0 width=5 height=3 format={fmt} bpp={bpp} row_bytes={5*bpp} mapped_row_pitch={5*bpp} full_width=5 full_height=3 source_width={sw} source_height=3 origin_x={ox} origin_y=0")
        for name,b in self.blobs.items():
            (self.root/(name+".bin")).write_bytes(b);lines.append(f"blob={name} bytes={len(b)}")
        (self.root/"metadata.txt").write_bytes(self.metadata)
        (self.root/"manifest.txt").write_text(f"format=AFWHandTrail1\nsample=0\neye=1\ngeneration=101\nfull_width=5\nfull_height=3\npayload_bytes={total}\nstatus=complete\nerror=\n"+"\n".join(lines)+"\n")

    def test_ui_transmittance_and_exports(self):
        r=inspect(self.root,self.root/"images")
        self.assertEqual(r["ui_mismatch_pixels"],0);self.assertEqual(r["ui_changed_rgb_pixels"],1)
        self.assertTrue((self.root/"images/after-ui.png").exists())

    def test_wrong_ui_eye(self):
        self.wrong_origin=True;self.write()
        with self.assertRaisesRegex(ValueError,"source eye"):inspect(self.root)

    def test_ui_failure_not_accepted(self):
        self.blobs["ui-complete"]=struct.pack("<I",0);self.write()
        with self.assertRaisesRegex(ValueError,"UI did not complete"):inspect(self.root)

    def test_missing_motion_plane(self):
        del self.arrays["history-camera-motion"];self.write()
        with self.assertRaisesRegex(ValueError,"missing edge"):inspect(self.root)

    def test_accepted_black_distinguished_from_unknown(self):
        self.arrays["history-color"][0,0,:3]=0
        self.arrays["after-history"][0,0]=[0,0,0,255]
        self.arrays["after-history"][0,1]=[0,0,0,0];self.write()
        r=inspect(self.root)
        self.assertEqual(r["inputs"]["history"]["black_clear_depth_pixels"],1)
        self.assertEqual(r["stages"]["after-history"]["accepted_black_sky_pixels"],1)
        self.assertEqual(r["stages"]["after-history"]["unknown_sky_pixels"],1)

    def test_actual_ui_mismatch_reported(self):
        self.arrays["after-ui"][0,0,0]=120;self.write()
        self.assertEqual(inspect(self.root)["ui_mismatch_pixels"],1)

    def test_full_grid_requires_explicit_provenance(self):
        self.metadata=self.metadata.replace(b"passive_edges",b"passive_parallax");self.write()
        with self.assertRaisesRegex(ValueError,"not a full-eye"):load(self.root,full_eye=True)


if __name__=="__main__":unittest.main()
