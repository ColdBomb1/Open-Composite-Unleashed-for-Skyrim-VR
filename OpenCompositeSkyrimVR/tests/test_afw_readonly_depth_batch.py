import copy
import unittest
from afw_readonly_depth_batch import accept_readonly, census
from test_afw_depth_write_revisions import command, descriptor, state, targets


def fixture():
    a=dict(complete=True,frames=[dict(run='r',frame=f) for f in (1,2)])
    expected={('r',f):dict(borrowedRootReads=7,geometrySyncBypassed=3) for f in (1,2)}
    events=[]
    for f in (1,2):
        events.append(('r',dict(event='native_coordinate_depth_end',frame=f,report=dict(materialDepthInputs=dict(
            rootReadPolicy='qualified_readonly_borrow',borrowedRootReads=7,failure='',nativeDepthImports=0,pendingCopies=0)))))
        events.append(('r',dict(event='native_geometry_route_end',frame=f,report=dict(
            geometrySyncPolicy='enabled_depth_or_stencil_tests',geometrySyncBypassed=3,geometryDepthImports=8))))
    return a,expected,events


class ReadOnlyDepthBatch(unittest.TestCase):
    def accept(self,mutate=None,pipeline=True):
        a,e,r=fixture()
        if mutate:mutate(a,e,r)
        return accept_readonly(a,pipeline,r,e)['complete']

    def test_complete(self):self.assertTrue(self.accept())

    def test_reject_borrow_count_mismatch(self):
        self.assertFalse(self.accept(lambda a,e,r:r[0][1]['report']['materialDepthInputs'].update(borrowedRootReads=8)))

    def test_reject_sync_count_mismatch(self):
        self.assertFalse(self.accept(lambda a,e,r:r[1][1]['report'].update(geometrySyncBypassed=4)))

    def test_reject_native_pixels(self):
        self.assertFalse(self.accept(lambda a,e,r:r[0][1]['report']['materialDepthInputs'].update(nativeDepthImports=1)))

    def test_reject_pending_snapshot(self):
        self.assertFalse(self.accept(lambda a,e,r:r[0][1]['report']['materialDepthInputs'].update(pendingCopies=1)))

    def test_reject_duplicate_and_missing(self):
        self.assertFalse(self.accept(lambda a,e,r:r.append(copy.deepcopy(r[0]))))
        self.assertFalse(self.accept(lambda a,e,r:r.pop()))

    def test_require_prior_pipeline(self):self.assertFalse(self.accept(pipeline=False))

    def test_shadow_root_reads(self):
        s=state([18]+[None]*7,descriptor(depthEnabled=False))
        s['ps']['bindings']=[dict(slot=0,view=dict(resource=10)),dict(slot=1,view=dict(resource=22))]
        result=census([targets(),s,command()],'r',set())
        self.assertEqual(result[('r',1)],dict(borrowedRootReads=1,geometrySyncBypassed=0))

    def test_compute_root_reads(self):
        s=dict(event='state',id=1,kind='compute',cs=dict(sha256='screen',bindings=[dict(slot=0,view=dict(resource=10))]))
        result=census([targets(),s,command()],'r',{'screen'})
        self.assertEqual(result[('r',1)]['borrowedRootReads'],1)

    def test_material_excluded_from_sync_bypass(self):
        for outputs,want in [(list(range(1,9)),0),([2]+[None]*7,1)]:
            s=state(outputs,descriptor(depthEnabled=False))
            self.assertEqual(census([targets(),s,command()],'r',set())[('r',1)]['geometrySyncBypassed'],want)

    def test_readonly_depth_or_stencil_tests_still_sync(self):
        for ds in (descriptor(),descriptor(depthEnabled=False,stencilEnabled=True)):
            s=state([2]+[None]*7,ds)
            self.assertEqual(census([targets(),s,command()],'r',set())[('r',1)]['geometrySyncBypassed'],0)

    def test_copied_depth_not_counted_as_direct_root(self):
        s=state([18]+[None]*7)
        s['ps']['bindings']=[dict(slot=0,view=dict(resource=22))]
        self.assertEqual(census([targets(),s,command()],'r',set())[('r',1)]['borrowedRootReads'],0)


if __name__=='__main__':unittest.main()
