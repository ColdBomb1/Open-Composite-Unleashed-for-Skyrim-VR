import copy
import unittest
from afw_connected_shadow_input import shadow_acceptance


class ShadowInputAcceptance(unittest.TestCase):
    def setUp(self):
        self.expected={('run',f):dict(producers=2,readers=9) for f in (1,2)}
        self.owners={k:dict(producerDraws=2,consumerReads=9,revision=17,nativeColorSeeds=0) for k in self.expected}
        self.streams={k:dict(report=dict(ownedShadowImports=1,ownedShadowRevision=17,
            auxiliaryColorCount=3,failures={},fullscreenDraws=17,nativeSeedAudit=dict(images=[]))) for k in self.expected}

    def result(self):return shadow_acceptance(self.expected,self.owners,self.streams,True)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_missing_frame(self):
        self.owners.pop(('run',2));self.assertFalse(self.result())
    def test_wrong_producer_count(self):
        self.owners[('run',1)]['producerDraws']=1;self.assertFalse(self.result())
    def test_missing_consumer(self):
        self.owners[('run',1)]['consumerReads']=8;self.assertFalse(self.result())
    def test_native_seed(self):
        self.streams[('run',1)]['report']['nativeSeedAudit']['images']=[dict(bindings=[dict(input=dict(kind=0,target=18))])]
        self.assertFalse(self.result())
    def test_old_revision(self):
        self.streams[('run',1)]['report']['ownedShadowRevision']=16;self.assertFalse(self.result())
    def test_incomplete_water(self):
        self.assertFalse(shadow_acceptance(self.expected,self.owners,self.streams,False)['complete'])


if __name__=='__main__':unittest.main()
