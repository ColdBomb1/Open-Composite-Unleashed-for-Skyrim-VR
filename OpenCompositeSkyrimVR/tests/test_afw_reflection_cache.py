import copy
import unittest

from afw_reflection_cache import reflection_evidence


class ReflectionEvidence(unittest.TestCase):
    def setUp(self):
        self.rows=[dict(event='frame_end',frame=i,colorFrame=True,reflectionCache=dict(enabled=True,sameThread=True,
            entries=100,bytes=1024*1024,hits=1000*(i+1),preparations=100,uncached=0,failures=0,
            frameHits=1000,framePreparations=100 if i==0 else 0,performanceMeasured=False)) for i in range(12)]
    def test_complete(self):self.assertTrue(reflection_evidence(self.rows)['complete'])
    def test_missing_frame(self):self.assertFalse(reflection_evidence(self.rows[:-1])['complete'])
    def test_disabled_or_failed(self):
        for key,value in (('enabled',False),('sameThread',False),('failures',1),('entries',513),('bytes',32*1024*1024+1),('frameHits',0)):
            rows=copy.deepcopy(self.rows);rows[-1]['reflectionCache'][key]=value
            self.assertFalse(reflection_evidence(rows)['complete'],key)
    def test_counter_reset(self):
        self.rows[-1]['reflectionCache']['hits']=1
        self.assertFalse(reflection_evidence(self.rows)['complete'])
    def test_no_new_gpu_claim(self):
        self.rows[-1]['reflectionCache']['performanceMeasured']=True
        self.assertFalse(reflection_evidence(self.rows)['complete'])


if __name__=='__main__':unittest.main()
