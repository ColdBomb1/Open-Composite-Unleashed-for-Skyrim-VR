import unittest
from afw_material_seed_cache import accept_seed_cache


class SeedCacheAcceptance(unittest.TestCase):
    def setUp(self):
        self.data=dict(complete=True,frames=[dict(run='run',frame=f,roles={'material':dict(
            expected=dict(allocations=1,bytes=128,targets={1:dict(width=8,height=4,format=28)}),
            owner=dict(compactSeeds=2,seedReuses=3,seedBytes=128,avoidedSeedBytes=384,
                       seedCache='compact_source_identity_and_revision'))}) for f in (1,2)])
    def result(self):return accept_seed_cache(self.data)['complete']
    def test_valid(self):self.assertTrue(self.result())
    def test_bad_images(self):self.data['complete']=False;self.assertFalse(self.result())
    def test_no_reuse(self):
        for f in self.data['frames']:f['roles']['material']['owner'].update(seedReuses=0,avoidedSeedBytes=0)
        self.assertFalse(self.result())
    def test_bad_bytes(self):
        self.data['frames'][0]['roles']['material']['owner']['avoidedSeedBytes']=385
        self.assertFalse(self.result())
    def test_missing_counter(self):
        self.data['frames'][0]['roles']['material']['owner'].pop('seedReuses')
        self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
