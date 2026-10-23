import unittest
from afw_owned_depth_atlas import accept_seed_lineage,accept_depth_atlas


class SeedLineageAcceptance(unittest.TestCase):
    def setUp(self):
        self.data=dict(complete=True,frames=[dict(run='run',frame=f,roles={role:dict(
            expected=dict(allocations=1,bytes=128,targets={1:dict(width=8,height=4,format=28)}),
            owner=dict(compactSeeds=2,seedReuses=0,seedBytes=128,avoidedSeedBytes=0,draws=8,
                consumerFlushes=1,deferredExportChecks=7,seedCache='compact_source_identity_and_revision'))
            for role in ('material','water','ui')}) for f in (1,2)])
    def result(self):return accept_seed_lineage(self.data)['complete']
    def test_initial_only(self):self.assertTrue(self.result())
    def test_extra_seed(self):self.data['frames'][0]['roles']['material']['owner']['compactSeeds']=4;self.assertFalse(self.result())
    def test_bad_pixels(self):self.data['complete']=False;self.assertFalse(self.result())
    def test_no_deferred_exports(self):self.data['frames'][0]['roles']['water']['owner']['deferredExportChecks']=0;self.assertFalse(self.result())
    def test_bad_bytes(self):self.data['frames'][0]['roles']['material']['owner']['seedBytes']=129;self.assertFalse(self.result())
    def test_incomplete_roles(self):self.data['frames'][0]['roles'].pop('ui');self.assertFalse(self.result())


class DepthAtlasAcceptance(unittest.TestCase):
    def setUp(self):
        self.atlas=dict(complete=True,frames=[dict(run='run',frame=f,roles={'material':dict(
            expected=dict(targets={1:dict(width=8,height=4)}))}) for f in (1,2)])
        self.events=[]
        for f in (1,2):
            self.events += [('run',dict(event='native_coordinate_depth_end',frame=f,report=dict(
                sharedDepthAtlas=True,ready=True,failure='',mainDepthAllocations=1,mainDepthBytes=128,depthClearCalls=1,clears=1))),
                ('run',dict(event='depth_stream_end',frame=f,report=dict(ownedDepthImports=4,ownedDepthFullCopies=4,ownedDepthFullBytes=512)))]
    def result(self):return accept_depth_atlas(self.atlas,True,self.events)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_bad_pixels(self):self.atlas['complete']=False;self.assertFalse(self.result())
    def test_double_copy(self):self.events[1][1]['report']['ownedDepthFullCopies']=8;self.assertFalse(self.result())
    def test_double_allocation(self):self.events[0][1]['report']['mainDepthAllocations']=2;self.assertFalse(self.result())
    def test_duplicate_report(self):self.events.append(self.events[0]);self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
