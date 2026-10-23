import unittest
from afw_post_draw_report import parse, report
from test_afw_draw_cost_report import fixture as old_fixture


def fixture():
    words=lambda n: ','.join(['0']*n)
    a='''AFW DrawIdentity V85 id=1 hash=123 bytes=456 resource=0
AFW DrawIdentity V85 id=2 hash=0 bytes=0 resource=1
AFW PostMethod V85 id=1 name=ISFullScreenVR
'''
    a+=f'AFW PostState V85 id=1 draw=1 method=1 observed=1 topology=4 viewports=1 scissors=0 stencilRef=0 sampleMask=4294967295 samplerMask=0 raster={words(10)} depth={words(13)} blend={words(66)} factor={words(4)} usage={words(7)}\n'
    a+='''AFW PostViewport V85 state=1 slot=0 words=0,0,1159798784,1159798784,0,1065353216
AFW PostBinding V85 state=1 kind=1 slot=0 resource=1 format=28 dimension=4 flags=0 range=0,0,0,0,0,0
AFW PostBinding V85 state=1 kind=0 slot=127 resource=2 format=28 dimension=4 flags=0 range=1,1,0,0,0,0
AFW PostFrame V85 id=1 seq=100 eye=0 events=3
AFW PostEvent V85 id=1 frame=1 ordinal=2 stage=27 key=42 state=0
AFW PostEvent V85 id=2 frame=1 ordinal=3 stage=31 key=1 state=1
AFW PostEvent V85 id=3 frame=1 ordinal=5 stage=29 key=1024 state=0
AFW PostLedger V85 states=1 frames=1 events=3 calls=1 failures=0 complete=1
'''
    b='''AFW Work render detail seq=100 eye=0 stage=game_other_compute id=42 calls=1
AFW Work render detail seq=100 eye=0 stage=game_draws id=1 calls=2
AFW Work render detail seq=100 eye=0 stage=game_transfers id=1024 calls=1
'''
    return a,b,{1:dict(rt=2,ds=0)},{1:{},2:{}},{1024:{}},{1:dict(kind=2),2:dict(kind=4)}


class PostDrawTests(unittest.TestCase):
    def test_valid(self):
        r=parse(*fixture());self.assertTrue(r['validInventory'],r['invalidReasons'])
        self.assertEqual(r['states'][1]['methodName'],'ISFullScreenVR')
        self.assertEqual(r['states'][1]['bindings'][1]['slot'],127)
    def reject(self,old,new):
        a,b,*rest=fixture();r=parse(a.replace(old,new),b,*rest)
        self.assertFalse(r['validInventory'],r)
    def test_missing_identity(self):self.reject('AFW DrawIdentity V85 id=1','missing id=1')
    def test_partial_identity(self):self.reject('hash=123','hash=0')
    def test_wrong_resource(self):self.reject('resource=2 format','resource=3 format')
    def test_wrong_output(self):self.reject('kind=1 slot=0 resource=1','kind=1 slot=0 resource=2')
    def test_missing_viewport(self):self.reject('AFW PostViewport','missing')
    def test_duplicate_viewport(self):
        a,b,*rest=fixture();line=next(x for x in a.splitlines() if 'AFW PostViewport' in x)
        r=parse(a+'\n'+line,b,*rest);self.assertFalse(r['validInventory'])
    def test_wrong_draw_count(self):self.reject('observed=1','observed=2')
    def test_wrong_event_count(self):self.reject('events=3 calls','events=4 calls')
    def test_wrong_frame(self):self.reject('seq=100','seq=101')
    def test_order(self):self.reject('ordinal=5','ordinal=2')
    def test_overflow(self):self.reject('failures=0','failures=1')
    def test_missing_compute(self):self.reject('stage=27 key=42','stage=27 key=43')
    def test_undeclared_input(self):self.reject('usage=0,0,0,0,0,0,0','usage=0,0,0,0,0,1,0')
    def test_unknown_shader_allowed_explicitly(self):
        a,b,*rest=fixture();r=parse(a.replace('hash=123 bytes=456','hash=0 bytes=0'),b,*rest)
        self.assertTrue(r['validInventory'],r['invalidReasons']);self.assertEqual(r['identities'][1]['hash'],0)
    def test_v84_cannot_claim_new_inventory(self):self.assertFalse(report(*old_fixture(),minimum=1)['validInventory'])


if __name__=='__main__':unittest.main()
