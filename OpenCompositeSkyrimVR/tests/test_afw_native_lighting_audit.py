import copy
import unittest
from afw_native_lighting_audit import accept_lighting
from afw_hdr_binding_expectations import input_descriptors


def fixture():
    expected={};rows=[]
    for frame in (10,11):
        e={};stages=[];size=0
        for name,count in [('burley_sss',1),('deferred_composite',3)]:
            outputs=[dict(slot=i,width=8,height=5,format=[26,28,34][i],target=None) for i in range(count)]
            e[name]=dict(dispatches=1,programs={name:1},outputs=outputs,groups=[1,1,1])
            results=[]
            for o in outputs:
                size+=2*o['width']*o['height']*4
                for eye in (0,1):
                    comparison=dict(available=True,changedBytes=0)
                    if o['format']==34:comparison['motionVectorDifference']=dict(nativeNonfinitePixels=0,compactNonfinitePixels=0)
                    results.append(dict(eye=eye,output=o['slot'],available=True,comparison=comparison))
            stages.append(dict(stage=name,draws=0,referenceDraws=0,dispatches=1,referenceDispatches=1,captured=True,programs={name:1},results=results))
        report=dict(failure='',diagnostic=True,nativeColorSeeds=0,referenceUsedByProduction=False,readbackBytes=size,readbackBudget=1024**3,allocatedBytes=100,memoryBudget=1536*1024**2)
        expected['run',frame]=e;rows.append(('run',dict(event='native_lighting_audit_end',frame=frame,results=stages,report=report)))
    return dict(complete=True),rows,expected


class Lighting(unittest.TestCase):
    def case(self,change=None):
        u,r,e=fixture()
        if change:change(u,r,e)
        return accept_lighting(u,iter(r),e)
    def test_exact(self):self.assertTrue(self.case()['complete'])
    def test_optional_sss(self):
        def change(u,r,e):
            for _,row in r:row['results'].pop(0);row['report']['readbackBytes']-=320
            for x in e.values():x.pop('burley_sss')
        self.assertTrue(self.case(change)['complete'])
    def test_missing_frame(self):self.assertFalse(self.case(lambda u,r,e:r.pop())['coverage'])
    def test_duplicate(self):self.assertFalse(self.case(lambda u,r,e:r.append(copy.deepcopy(r[0])))['coverage'])
    def test_program(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['results'][0].update(programs={'wrong':1}))['coverage'])
    def test_dispatch_count(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['results'][0].update(referenceDispatches=2))['coverage'])
    def test_missing_output(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['results'][1]['results'].pop())['coverage'])
    def test_motion_invalid(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['results'][1]['results'][-1]['comparison']['motionVectorDifference'].update(compactNonfinitePixels=1))['complete'])
    def test_pixel_difference(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['results'][0]['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_reference_feed(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['report'].update(referenceUsedByProduction=True))['coverage'])
    def test_readback(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['report'].update(readbackBytes=1))['coverage'])
    def test_unavailable(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['results'][0]['results'][0].update(available=False))['coverage'])
    def test_upstream_failure(self):self.assertFalse(self.case(lambda u,r,e:u.update(complete=False))['complete'])
    def test_extra_stage(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['results'].append(copy.deepcopy(r[0][1]['results'][0])))['coverage'])
    def test_unknown_output(self):self.assertFalse(self.case(lambda u,r,e:r[0][1]['results'][1]['results'][-1].update(output=9))['coverage'])


class BindingExpectations(unittest.TestCase):
    def resources(self,w=8):return {2:dict(kind=3,width=w,height=5,format=26)}
    def reflected(self):return dict(type=2,slot=0,view=dict(resource=2,dimension=4))
    def test_reflected(self):self.assertEqual(len(input_descriptors([self.reflected()],self.resources())),1)
    def test_stripped(self):
        b=self.reflected();b.update(type=None,source='executable_declaration',bindingClass='shader_resource')
        self.assertEqual(input_descriptors([b],self.resources()),input_descriptors([self.reflected()],self.resources()))
    def test_odd_duplicate(self):self.assertEqual(len(input_descriptors([self.reflected(),self.reflected()],self.resources(5))),2)
    def test_missing_view(self):
        with self.assertRaises(AssertionError):input_descriptors([dict(type=2)],self.resources())
    def test_empty(self):
        with self.assertRaises(AssertionError):input_descriptors([],self.resources())


if __name__=='__main__':unittest.main()
