import copy
import unittest
from afw_water_detail import water_detail_evidence


def rows():
    result=[('run',dict(event='header',finishedWaterDetail=True))]
    for i in range(4):
        frame=100+i;generation=20+i;eye=i%2
        result.append(('run',dict(event='finished_frame_warp',frame=frame,generation=generation,sourceEye=eye,waterDetail=dict(
            enabled=True,applied=True,depthChanged=False,nativeDraws=0,gamePostProcessing=False,qualityCertified=False,
            source=dict(ready=True,borrowedPlanes=2,copies=0,nativeInputs=0,diagnosticInputs=0,frame=frame,generation=generation,eye=eye)))))
    return result


class WaterDetailCollector(unittest.TestCase):
    def test_complete(self):self.assertTrue(water_detail_evidence(rows())['complete'])
    def test_reject_missing_or_inactive(self):
        for key,value in [('applied',False),('depthChanged',True),('nativeDraws',1),('gamePostProcessing',True)]:
            r=rows();r[2][1]['waterDetail'][key]=value;self.assertFalse(water_detail_evidence(r)['complete'])
        self.assertFalse(water_detail_evidence(rows()[:-1])['complete'])
    def test_reject_source_identity_or_provenance(self):
        for key,value in [('frame',99),('generation',99),('eye',2),('copies',1),('nativeInputs',1),('diagnosticInputs',1),('ready',False)]:
            r=rows();r[1][1]['waterDetail']['source'][key]=value;self.assertFalse(water_detail_evidence(r)['complete'])


if __name__=='__main__':unittest.main()
