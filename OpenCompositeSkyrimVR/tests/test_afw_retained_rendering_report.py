import unittest
from afw_retained_rendering_report import report
from afw_render_pass_report import EXTRA
from afw_runtime_profile_report import fields
from test_afw_render_pass_report import render_fixture

def fixture():
    inp,back=render_fixture();inp=inp.replace('V76','V79');back=back.replace('V76','V79')
    extra=[]
    for line in back.splitlines():
        if 'AFW Work frame ' not in line:continue
        f=fields(line);key=f"phase={f['phase']} seq={f['seq']} eye={f['eye']}"
        for s in EXTRA:extra.append(f'AFW Work render stage {key} stage={s} exclusiveMs=0 inclusiveMs=0 calls=0 cpuExclusiveMs=0 cpuInclusiveMs=0')
        extra.append(f'AFW Work render detail {key} stage=game_deferred id=17 exclusiveMs=0.25 calls=1 cpuExclusiveMs={.25/3}')
    inp+='\nAFW RenderCatalog V79 id=17 bytes=128 hash=123 label=deferred name=Deferred.hlsl groups=8,8,1 bindings=none'
    return inp,back+'\n'+'\n'.join(extra)

class RetainedTests(unittest.TestCase):
    def test_valid(self):
        r=report(*fixture(),minimum=1);self.assertTrue(r['validAttribution'],r['invalidReasons'])
        d=r['modes']['afw'][0];self.assertEqual(d['label'],'Deferred.hlsl');self.assertEqual(d['exclusiveMs']['mean'],.25)
        self.assertEqual(d['shader']['groups'],'8,8,1')
    def reject(self,transform):
        a,b=fixture();r=report(a,transform(b),minimum=1);self.assertFalse(r['validAttribution'],r)
    def test_missing(self):self.reject(lambda b:'\n'.join(l for l in b.splitlines() if not 'AFW Work render detail' in l))
    def test_wrong_id_pair(self):self.reject(lambda b:b.replace('stage=game_deferred id=17','stage=game_final id=1',1))
    def test_duplicate(self):self.reject(lambda b:b+'\n'+next(l for l in b.splitlines() if 'AFW Work render detail' in l))
    def test_gpu_conservation(self):self.reject(lambda b:b.replace('id=17 exclusiveMs=0.25','id=17 exclusiveMs=0.3',1))
    def test_cpu_conservation(self):self.reject(lambda b:b.replace('id=17 exclusiveMs=0.25 calls=1 cpuExclusiveMs=0.08333333333333333','id=17 exclusiveMs=0.25 calls=1 cpuExclusiveMs=1',1))
    def test_nonfinite(self):self.reject(lambda b:b.replace('id=17 exclusiveMs=0.25','id=17 exclusiveMs=nan',1))
    def test_missing_catalog_is_explicit(self):
        a,b=fixture();a='\n'.join(l for l in a.splitlines() if 'AFW RenderCatalog' not in l)
        r=report(a,b,minimum=1);self.assertTrue(r['validAttribution'],r['invalidReasons']);self.assertFalse(r['modes']['afw'][0]['identityKnown'])
    def test_calls(self):self.reject(lambda b:b.replace('id=17 exclusiveMs=0.25 calls=1','id=17 exclusiveMs=0.25 calls=0',1))

if __name__=='__main__':unittest.main()
