import unittest
from afw_copy_ledger_report import report
from test_afw_retained_rendering_report import fixture as retained_fixture

def fixture():
    inp,back=retained_fixture()
    back=back.replace('game_deferred','TEMP').replace('game_transfers','game_deferred').replace('TEMP','game_transfers').replace('stage=game_transfers id=17','stage=game_transfers id=1024')
    n=back.count('stage=game_transfers id=1024')
    inp+='\nAFW CopyResource V81 id=1 dimension=3 width=100 height=100 depth=1 format=28 mips=1 array=1 samples=1 bind=40 usage=0 misc=0 cpu=0 name=MAIN'
    inp+='\nAFW CopyResource V81 id=2 dimension=3 width=100 height=100 depth=1 format=28 mips=1 array=1 samples=1 bind=40 usage=0 misc=0 cpu=0 name=COPY'
    inp+=f'\nAFW CopyCall V81 id=1024 kind=1 src=1 dst=2 srcSub=0 dstSub=0 offset=0,0,0 hasBox=0 box=0,0,0,0,0,0 module=CommunityShaders.dll rva=128 flags=1 observed={n}'
    inp+=f'\nAFW CopyLedger V81 resources=2 copies=1 bindings=0 failures=0 copyEvents={n} computeEvents=0 complete=1'
    return inp,back

class CopyTests(unittest.TestCase):
    def test_valid(self):
        r=report(*fixture(),minimum=1);self.assertTrue(r['validAttribution'],r['invalidReasons']);self.assertEqual(r['modes']['afw'][0]['exclusiveMs']['mean'],.25)
        self.assertEqual(r['modes']['native'][0]['destination']['name'],'COPY')
    def reject(self,a=lambda s:s,b=lambda s:s):
        x,y=fixture();r=report(a(x),b(y),minimum=1);self.assertFalse(r['validAttribution'],r)
    def test_overflow(self):self.reject(lambda s:s.replace('failures=0','failures=1'))
    def test_missing_completion(self):self.reject(lambda s:s.replace('AFW CopyLedger','missing'))
    def test_missing_resource(self):self.reject(lambda s:s.replace('AFW CopyResource V81 id=2','missing'))
    def test_missing_copy(self):self.reject(lambda s:s.replace('AFW CopyCall','missing'))
    def test_count(self):self.reject(lambda s:s.replace('copies=1','copies=2'))
    def test_box(self):self.reject(lambda s:s.replace('box=0,0,0,0,0,0','box=0,0,0,1'))
    def test_aggregate_fallback(self):self.reject(b=lambda s:s.replace('id=1024','id=1'))
    def test_unknown_detail(self):self.reject(b=lambda s:s.replace('id=1024','id=1025'))
    def test_nan(self):self.reject(b=lambda s:s.replace('id=1024 exclusiveMs=0.25','id=1024 exclusiveMs=nan'))
    def test_observed_mismatch(self):self.reject(lambda s:s.replace('computeEvents=0','computeEvents=1'))
    def test_duplicate(self):self.reject(lambda s:s+'\n'+next(x for x in s.splitlines() if 'AFW CopyCall' in x))
    def test_bindings_are_candidates(self):
        a,b=fixture();a=a.replace('bindings=0 failures=0','bindings=1 failures=0')+'\nAFW CopyBinding V81 shader=17 kind=0 slot=4 resource=2 format=28 dimension=4 range=0,1,0,0,0,0'
        r=report(a,b,minimum=1);self.assertTrue(r['validAttribution'],r['invalidReasons']);self.assertEqual(r['modes']['afw'][0]['boundComputeSlots'][0]['shaderInfo']['name'],'Deferred.hlsl')
    def test_unresolved_binding(self):self.reject(lambda s:s+'\nAFW CopyBinding V81 shader=17 kind=0 slot=4 resource=3 format=28 dimension=4 range=0,1,0,0,0,0')
    def test_ordinary_timings_unchanged(self):
        a,b=fixture();r=report(a,b,minimum=1)
        from afw_retained_rendering_report import report as prior
        self.assertEqual(r['retained']['coarse'],prior(a,b,minimum=1)['coarse'])

if __name__=='__main__':unittest.main()
