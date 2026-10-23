import unittest
import tempfile
from pathlib import Path
from unittest.mock import patch
import numpy as np
import afw_finished_output as output
from afw_finished_output import analyze
from test_afw_rolling_history import fixture as rolling_fixture


def fixture():
    rows=rolling_fixture();rows[0][1]['finishedOutputCapture']=True
    for index in range(4):
        planes=[dict(plane=name,file=f'{index+1}-{name}.bin',width=3647,height=3647,
                     bytes=3647*3647*4,sha256='a'*64,format=fmt)
                for name,fmt in [('world',28),('composite',28),('depth',44),('motion',34),('ui',28)]] if index>=2 else []
        rows.append(('run',dict(event='finished_frame_output',frame=index+1,phase=3,eye=index%2,
            generation=index+10,ready=True,requested=True,failure='',width=3647,height=3647,
            tonePasses=1,worldPasses=1,uiPasses=1,worldRevision=2,compositeRevision=3,
            snapshotBytes=3647*3647*4*5,nativeAliases=False,postprocessAfterSeal=False,planes=planes)))
    return rows


class FinishedOutputTests(unittest.TestCase):
    def output(self,rows,frame=3):
        return next(row for _,row in rows if row['event']=='finished_frame_output' and row['frame']==frame)

    def test_complete(self):self.assertTrue(analyze(fixture(),True)['complete'])
    def transfer(self):
        rows=fixture();rows[0][1]['finishedSourceTransfer']=True
        for _,row in rows:
            if row['event']=='finished_frame_output':
                row.update(snapshotBytes=3647*3647*4,transferredPlanes=4,transferredBytes=3647*3647*16)
        return rows
    def test_transferred_output(self):self.assertTrue(analyze(self.transfer(),True)['complete'])
    def test_transfer_requires_opt_in(self):
        rows=self.transfer();rows[0][1].pop('finishedSourceTransfer');self.assertFalse(analyze(rows,True)['complete'])
    def test_transfer_missing_plane(self):
        rows=self.transfer();self.output(rows)['transferredPlanes']=3;self.assertFalse(analyze(rows,True)['complete'])
    def test_transfer_wrong_bytes(self):
        rows=self.transfer();self.output(rows)['transferredBytes']-=4;self.assertFalse(analyze(rows,True)['complete'])
    def test_transfer_extra_copy(self):
        rows=self.transfer();self.output(rows)['snapshotBytes']*=5;self.assertFalse(analyze(rows,True)['complete'])
    def test_copied_output_rejects_transfer_claim(self):
        rows=fixture();self.output(rows)['transferredPlanes']=4;self.assertFalse(analyze(rows,True)['complete'])
    def test_no_output(self):
        rows=[r for r in fixture() if r[1]['event']!='finished_frame_output']
        self.assertFalse(analyze(rows,True)['complete'])
    def test_unsealed(self):
        rows=fixture();self.output(rows)['ready']=False
        self.assertFalse(analyze(rows,True)['complete'])
    def test_wrong_eye(self):
        rows=fixture();self.output(rows)['eye']=1
        self.assertFalse(analyze(rows,True)['complete'])
    def test_native_alias(self):
        rows=fixture();self.output(rows)['nativeAliases']=True
        self.assertFalse(analyze(rows,True)['complete'])
    def test_late_post(self):
        rows=fixture();self.output(rows)['postprocessAfterSeal']=True
        self.assertFalse(analyze(rows,True)['complete'])
    def test_stereo_size(self):
        rows=fixture();self.output(rows)['width']=7294
        self.assertFalse(analyze(rows,True)['complete'])
    def test_missing_ui(self):
        rows=fixture();self.output(rows)['uiPasses']=0
        self.assertFalse(analyze(rows,True)['complete'])
    def test_stale_composite(self):
        rows=fixture();self.output(rows)['compositeRevision']=2
        self.assertFalse(analyze(rows,True)['complete'])
    def test_missing_image(self):
        rows=fixture();self.output(rows)['planes'].pop()
        self.assertFalse(analyze(rows,True)['complete'])
    def test_duplicate_frame(self):
        rows=fixture();self.output(rows)['frame']=1
        self.assertFalse(analyze(rows,True)['complete'])
    def test_wrong_motion_format(self):
        rows=fixture();self.output(rows)['planes'][3]['format']=28
        self.assertFalse(analyze(rows,True)['complete'])
    def test_saved_images(self):
        with tempfile.TemporaryDirectory() as temp,patch.object(output,'BASE',Path(temp)):
            folder=Path(temp)/'runtime/run/finished-frames';folder.mkdir(parents=True)
            planes=[]
            for name in ['world','composite','depth','motion','ui']:
                data=np.full((2,3,4),100,dtype=np.uint8)
                if name=='depth':data=np.full((2,3),123,dtype='<u4')
                if name=='motion':data=np.full((2,3,2),.125,dtype='<f2')
                file=folder/(name+'.bin');data.tofile(file)
                planes.append(dict(plane=name,file=file.name,bytes=file.stat().st_size,sha256=output.sha(file),width=3,height=2))
            row=dict(run='run',frame=1,eye=0,planes=planes)
            result=output.analyze_files([row])
            self.assertTrue(result[0]['verified']);self.assertEqual(result[0]['uiChangedPixels'],0)
            motion=next(x for x in result[0]['planes'] if x['plane']=='motion')
            self.assertEqual(motion['nonfinite'],0)
            # A checksum mismatch rejects a corrupted plane before decoding.
            (folder/'world.bin').write_bytes(b'broken')
            self.assertFalse(output.analyze_files([row])[0]['verified'])
    def test_nonfinite_motion(self):
        with tempfile.TemporaryDirectory() as temp,patch.object(output,'BASE',Path(temp)):
            folder=Path(temp)/'runtime/run/finished-frames';folder.mkdir(parents=True)
            file=folder/'motion.bin';np.array([np.inf,0],dtype='<f2').tofile(file)
            plane=dict(plane='motion',file=file.name,bytes=4,sha256=output.sha(file),width=1,height=1)
            self.assertFalse(output.analyze_files([dict(run='run',frame=1,eye=0,planes=[plane])])[0]['verified'])


if __name__=='__main__':unittest.main()
