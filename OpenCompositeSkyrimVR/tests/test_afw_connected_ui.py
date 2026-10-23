import unittest
from afw_connected_ui import accept_ui


class UIAcceptance(unittest.TestCase):
    def setUp(self):
        self.expected={('run',f):dict(producers=2,readers=1,unknownWriters=0) for f in (1,2)}
        self.owners={k:dict(producerDraws=2,depthDraws=2,consumerReads=1,nativeColorSeeds=0,
            owner=dict(draws=2,failure='',nativeColorSeeds=0),readbackBudgetAvailable=True,
            results=[dict(eye=e,available=True,comparison=dict(changedBytes=0)) for e in (0,1)]) for k in self.expected}
        self.streams={k:dict(report=dict(auxiliaryColorCount=4,fullscreenDraws=17,failures={},nativeSeedAudit=dict(images=[]))) for k in self.expected}
    def result(self,complete=True):return accept_ui(self.expected,self.owners,self.streams,complete)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_missing_frame(self):self.owners.pop(('run',2));self.assertFalse(self.result())
    def test_unknown_writer(self):self.expected['run',1]['unknownWriters']=1;self.assertFalse(self.result())
    def test_missing_producer(self):self.owners['run',1]['producerDraws']=1;self.assertFalse(self.result())
    def test_missing_consumer(self):self.owners['run',1]['consumerReads']=0;self.assertFalse(self.result())
    def test_pixel_difference(self):self.owners['run',1]['results'][0]['comparison']['changedBytes']=1;self.assertFalse(self.result())
    def test_readback_missing(self):self.owners['run',1]['readbackBudgetAvailable']=False;self.assertFalse(self.result())
    def test_inherited_failure(self):self.assertFalse(self.result(False))
    def test_native_ui_seed(self):
        self.streams['run',1]['report']['nativeSeedAudit']['images']=[dict(bindings=[dict(input=dict(kind=0,target=14))])]
        self.assertFalse(self.result())
    def test_remaining_steady_state_seed(self):
        self.streams['run',2]['report']['nativeSeedAudit']['images']=[dict(bindings=[dict(input=dict(kind=0,target=3))])]
        self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
