import copy
import unittest
from afw_native_reflection_batch import accept,PROGRAMS


def fixture():
    expected={};rows=[]
    for frame in (1,2):
        stages=[];produced=[];e={}
        for name,(code,target,compute) in PROGRAMS.items():
            e[name]=dict(draws=int(not compute),dispatches=int(compute),programs={code:1},width=7,height=5,bytesPerPixel=8)
            values=[dict(eye=i,output=0,available=True,comparison=dict(available=True,changedBytes=0)) for i in (0,1)]
            stages.append(dict(stage=name,captured=True,draws=int(not compute),referenceDraws=2*int(not compute),
                dispatches=int(compute),referenceDispatches=2*int(compute),programs={code:1},results=values))
            if not compute:produced.append(dict(stage=name,draws=1,cameraDraws=2,referenceDraws=0,dispatches=0,exports=1,programs={code:1}))
        common=dict(failure='',referenceUsedByProduction=False,nativeColorSeeds=0,depthCopies=0,allocatedBytes=100,memoryBudget=200)
        rows.append(('run',dict(event='native_reflection_batch_end',frame=frame,results=stages,
            report=dict(common,diagnostic=True,readbackBytes=2560,readbackBudget=3000),
            producer=dict(enabled=True,stages=produced,report=dict(common,diagnostic=False,readbackBytes=0)))))
        expected['run',frame]=e
    return dict(complete=True),rows,expected


class ReflectionBatch(unittest.TestCase):
    def case(self,change=None):
        p,r,e=fixture()
        if change:change(p,r,e)
        return accept(p,r,e)
    def test_exact(self):self.assertTrue(self.case()['allFourExact'])
    def test_blur_difference_is_reported(self):
        r=self.case(lambda p,r,e:r[0][1]['results'][2]['results'][0]['comparison'].update(changedBytes=4))
        self.assertTrue(r['complete']);self.assertFalse(r['allFourExact'])
    def test_raster_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['results'][0]['results'][0]['comparison'].update(changedBytes=4))['complete'])
    def test_missing_stage(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['results'].pop())['coverage'])
    def test_duplicate(self):self.assertFalse(self.case(lambda p,r,e:r.append(copy.deepcopy(r[0])))['coverage'])
    def test_wrong_program(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['results'][0].update(programs={'wrong':1}))['coverage'])
    def test_unowned_reference(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['report'].update(referenceUsedByProduction=True))['coverage'])
    def test_readback(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['report'].update(readbackBytes=2559))['coverage'])
    def test_producer_wrong_draw(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['stages'][0].update(cameraDraws=1))['coverage'])


if __name__=='__main__':unittest.main()
