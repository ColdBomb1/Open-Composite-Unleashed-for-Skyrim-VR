import copy
import unittest

from afw_forward_materials import accept_forward, census
from test_afw_depth_write_revisions import targets, state, command, descriptor


def fixture():
    atlas=dict(complete=True,frames=[dict(run='r',frame=i) for i in (1,2)])
    expected={('r',i):dict(draws=9,bytes=1400,programs={'p':9},depthBindings={'p:3':7},velocityClears=1,issues=[]) for i in (1,2)}
    rows=[]
    for i in (1,2):
        rows.append(('r',dict(event='native_forward_materials_end',frame=i,depthDraws=9,readbackBudgetAvailable=True,
            auditReadbackBytes=2800,auditReadbackTotal=2800*i,
            referenceBoundary='last_forward_export_per_target',owner=dict(failure='',draws=9,images=3,allocationCount=3,bytes=1400,
            nativeColorSeeds=0,oneCameraPerDraw=True,nativePixelShaderPreserved=True,consumerFlushes=3),
            results=[dict(target=t,eye=e,drawsAtCapture=9,comparison=dict(available=True,changedBytes=0)) for t in (1,85,3) for e in (0,1)])))
        rows.append(('r',dict(event='native_coordinate_depth_end',frame=i,report=dict(forwardDraws=9,forwardPrograms={'p':9},
            forwardOwnedDepthInputBindings={'p:3':7},forwardNativeScreenInputBindings={}))))
    return atlas,expected,rows


def records(**changes):
    ts=targets();ts['slots'] += [dict(kind=0,target=t,resource=t+100) for t in (1,85,3)]
    s=state([101,185,103]+[None]*5,descriptor(**changes),('v','p'));c=command();c['instances']=2
    rs=[dict(event='resource',id=t+100,kind=3,width=10,height=10,mips=1,arraySize=1,samples=1,quality=0,format=f) for t,f in ((1,10),(85,49),(3,28))]
    return rs+[ts,dict(event='resource_operation',frame=1,operation='ClearRenderTargetView',view=dict(resource=185)),s,c]


class ForwardMaterials(unittest.TestCase):
    def accept(self,change=None,pipeline=True):
        a,e,r=fixture()
        if change:change(a,e,r)
        return accept_forward(a,pipeline,r,e)['complete']

    def test_accept(self):self.assertTrue(self.accept())
    def test_prior_required(self):self.assertFalse(self.accept(pipeline=False))
    def test_missing_and_duplicate_events(self):
        self.assertFalse(self.accept(lambda a,e,r:r.pop()))
        self.assertFalse(self.accept(lambda a,e,r:r.append(copy.deepcopy(r[0]))))
    def test_color_difference(self):self.assertFalse(self.accept(lambda a,e,r:r[0][1]['results'][0]['comparison'].update(changedBytes=1)))
    def test_stale_snapshot(self):self.assertFalse(self.accept(lambda a,e,r:r[0][1]['results'][0].update(drawsAtCapture=8)))
    def test_missing_velocity_eye(self):self.assertFalse(self.accept(lambda a,e,r:r[0][1]['results'].pop()))
    def test_native_seed(self):self.assertFalse(self.accept(lambda a,e,r:r[0][1]['owner'].update(nativeColorSeeds=1)))
    def test_unknown_screen_input(self):self.assertFalse(self.accept(lambda a,e,r:r[1][1]['report'].update(forwardNativeScreenInputBindings={'p:5':1})))
    def test_wrong_program_count(self):self.assertFalse(self.accept(lambda a,e,r:r[1][1]['report'].update(forwardPrograms={'p':8})))
    def test_census_three_targets(self):
        c=census(records(),'r')['r',1]
        self.assertEqual((c['draws'],c['readOnly'],c['writing'],c['bytes'],c['instances']),(1,1,0,1400,2))
        self.assertEqual(c['issues'],[])
    def test_census_writing(self):self.assertEqual(census(records(depthWriteMask=1),'r')['r',1]['writing'],1)
    def test_census_clear_required(self):
        r=[x for x in records() if x['event']!='resource_operation']
        self.assertIn('velocity_read_before_clear',census(r,'r')['r',1]['issues'])
    def test_census_odd_instances(self):
        r=records();r[-1]['instances']=3
        self.assertIn('invalid_stereo_instances',census(r,'r')['r',1]['issues'])
    def test_census_reject_other_layouts(self):
        for outputs in ([101,103,185]+[None]*5,[101,185]+[None]*6,[101,185,103,222]+[None]*4):
            r=records();r[-2]['outputs']=[dict(resource=o) if o else None for o in outputs]
            self.assertEqual(census(r,'r')['r',1]['draws'],0)


if __name__=='__main__':unittest.main()
