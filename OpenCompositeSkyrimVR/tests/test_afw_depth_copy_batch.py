import copy
import unittest

from afw_depth_copy_batch import COPY_POLICY, EXTRACT_POLICY, accept_batch, accept_reused_snapshots, snapshot_census
from test_afw_depth_write_revisions import command, descriptor, state, targets


def fixture():
    atlas=dict(complete=True,frames=[dict(run='r',frame=f) for f in (1,2)])
    expected={('r',f):dict(copyEvents=4,reusedCopyEvents=1) for f in (1,2)}
    events=[]
    for f in (1,2):
        events.append(('r',dict(event='native_coordinate_depth_end',frame=f,report=dict(mainDepthBytes=128,
            materialDepthInputs=dict(copyReusePolicy=COPY_POLICY,copyEvents=4,reusedCopyEvents=1,pendingCopies=0)))))
        events.append(('r',dict(event='depth_stream_end',frame=f,report=dict(ownedDepthImports=3,
            ownedDepthCopyPolicy=EXTRACT_POLICY,ownedDepthExtractCopies=6,ownedDepthExtractBytes=384,
            ownedDepthIntermediateCopies=0,ownedDepthFullCopies=3))))
    return atlas,expected,events


def snapshot_fixture():
    atlas=dict(complete=True,frames=[dict(run='r',frame=f,roles={'material':dict(
        expected=dict(targets={1:dict(width=8,height=4)}))}) for f in (1,2)])
    events=[('r',dict(event='native_coordinate_depth_end',frame=f,report=dict(materialDepthInputs=dict(
        allocatedSnapshots=3,sharedSnapshots=3,physicalImages=3,allocationBytes=384,textureCopies=4,copiedBytes=512,
        copyEvents=4,rootRefreshes=1,reusedCopyEvents=1,copyReusePolicy=COPY_POLICY,
        failure='',nativeDepthImports=0,pendingCopies=0,snapshots=3)))) for f in (1,2)]
    return atlas,events


def op(source,dest,frame=1):
    return dict(event='resource_operation',operation='CopyResource',frame=frame,source=source,destination=dest)


class DepthCopyBatch(unittest.TestCase):
    def accept(self,mutate=None,pipeline=True):
        a,e,events=fixture()
        if mutate:mutate(a,e,events)
        return accept_batch(a,pipeline,events,e)['complete']

    def test_both_optimizations_pass(self):self.assertTrue(self.accept())

    def test_reject_intermediate_copy(self):
        self.assertFalse(self.accept(lambda a,e,r:r[1][1]['report'].update(ownedDepthIntermediateCopies=1)))

    def test_reject_wrong_extract_bytes(self):
        self.assertFalse(self.accept(lambda a,e,r:r[1][1]['report'].update(ownedDepthExtractBytes=383)))

    def test_reject_wrong_snapshot_reuse(self):
        self.assertFalse(self.accept(lambda a,e,r:r[0][1]['report']['materialDepthInputs'].update(reusedCopyEvents=2)))

    def test_reject_duplicate(self):
        self.assertFalse(self.accept(lambda a,e,r:r.append(copy.deepcopy(r[0]))))

    def test_reject_missing_and_prior_failure(self):
        self.assertFalse(self.accept(lambda a,e,r:r.pop()))
        self.assertFalse(self.accept(pipeline=False))

    def test_snapshot_accounting_retains_logical_copies(self):
        a,e=snapshot_fixture();original=copy.deepcopy(e)
        result=accept_reused_snapshots(a,True,e)
        self.assertTrue(result['complete']);self.assertEqual(e,original)
        self.assertEqual(result['frames'][0]['textureCopies'],4)
        self.assertEqual(result['frames'][0]['logicalCopyEvents'],4)

    def test_snapshot_rejects_negative_reuse(self):
        a,e=snapshot_fixture();e[0][1]['report']['materialDepthInputs']['reusedCopyEvents']=-1
        self.assertFalse(accept_reused_snapshots(a,True,e)['complete'])

    def test_snapshot_requires_explicit_policy(self):
        a,e=snapshot_fixture();del e[0][1]['report']['materialDepthInputs']['copyReusePolicy']
        self.assertFalse(accept_reused_snapshots(a,True,e)['complete'])

    def test_census_reuse_and_writer_invalidation(self):
        records=[targets(),dict(event='resource_operation',operation='ClearDepthStencilView',frame=1,destination=10),
            op(10,20),op(10,20),state([None]*8,descriptor(depthWriteMask=1)),command(),op(10,20)]
        self.assertEqual(snapshot_census(records,'r'),{('r',1):dict(copyEvents=3,reusedCopyEvents=1)})

    def test_preclear_copy_is_not_reusable(self):
        self.assertEqual(snapshot_census([targets(),op(10,20),op(10,20)],'r'),
            {('r',1):dict(copyEvents=0,reusedCopyEvents=0)})

    def test_same_version_from_different_source(self):
        records=[targets(),dict(event='resource_operation',operation='ClearDepthStencilView',frame=1,destination=10),
            op(10,20),op(20,30),op(10,30)]
        self.assertEqual(snapshot_census(records,'r'),{('r',1):dict(copyEvents=3,reusedCopyEvents=1)})


if __name__=='__main__':unittest.main()
