import unittest
from afw_selective_material_exports import accept_exports


class ExportAcceptance(unittest.TestCase):
    def setUp(self):
        self.atlas=dict(complete=True,frames=[dict(run='run',frame=f,roles={role:dict(
            expected=dict(allocations=1,bytes=128,targets={1:dict(width=8,height=4,format=28)}),
            owner=dict(draws=8,consumerFlushes=2,exportBytes=256,deferredExportChecks=6,
                       exportPolicy='referenced_inputs_or_foreign_outputs')) for role in ('material','water','ui')}) for f in (1,2)])
    def result(self):return accept_exports(self.atlas,True)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_bad_water(self):self.assertFalse(accept_exports(self.atlas,False)['complete'])
    def test_bad_images(self):self.atlas['complete']=False;self.assertFalse(self.result())
    def test_no_reduction(self):
        self.atlas['frames'][0]['roles']['water']['owner'].update(consumerFlushes=8,exportBytes=1024)
        self.assertFalse(self.result())
    def test_bad_bytes(self):self.atlas['frames'][0]['roles']['material']['owner']['exportBytes']=257;self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
