import unittest
from afw_material_export_boundaries import accept_boundaries


class ExportBoundaryAcceptance(unittest.TestCase):
    def setUp(self):
        self.atlas=dict(complete=True,frames=[dict(run='run',frame=f,roles={role:dict(owner=dict(
            consumerFlushes=16,exportBytes=1024,deferredExportChecks=10,operationExports=1,
            operationDeferredChecks=3)) for role in ('material','water','ui')}) for f in (1,2)])
        self.events=[('run',dict(event='frame_end',frame=f,materialSnapshotRequests=2,
            selectedFamilyDraws=19,issued=2,skipped={})) for f in (1,2)]
        self.counts={('run',1):19,('run',2):19}
        self.reference=dict(complete=True,frames=[dict(exports=160,logicalExportBytes=10000)]*2)
    def result(self,exports=True):
        return accept_boundaries(self.atlas,exports,self.events,self.counts,self.reference)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_failed_pixels(self):self.atlas['complete']=False;self.assertFalse(self.result())
    def test_failed_exports(self):self.assertFalse(self.result(False))
    def test_duplicate_end(self):self.events.append(self.events[0]);self.assertFalse(self.result())
    def test_missing_end(self):self.events.pop();self.assertFalse(self.result())
    def test_missing_snapshot(self):self.events[0][1]['materialSnapshotRequests']=1;self.assertFalse(self.result())
    def test_no_reduction(self):self.atlas['frames'][0]['roles']['material']['owner']['consumerFlushes']=160;self.assertFalse(self.result())
    def test_independent_family_census(self):self.counts['run',1]=18;self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
