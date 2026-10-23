import copy
import unittest
from afw_producer_batch import evidence


class ProducerBatchTests(unittest.TestCase):
    def fixture(self):
        return ([dict(event='producer_frame_end', producerStateEntries=8, producerStateBuilds=8,
                      producerStateHits=200, producerStateEvictions=0)],
                [dict(event='frame_end',colorFrame=True),
                 dict(producer=dict(diagnostic=False,atlasInputReuses=3,avoidedInputPackBytes=12345))])

    def test_success_is_not_performance_or_replacement(self):
        r=evidence(*self.fixture())
        self.assertTrue(r['complete'])
        for k in ('performanceMeasured','wholePipelineReady','nativeRenderingSuppressed'):
            self.assertFalse(r[k])

    def test_missing_or_uncached_commands_fail(self):
        e,r=self.fixture()
        self.assertFalse(evidence([],r)['complete'])
        for k,value in [('producerStateEntries',513),('producerStateEntries',None),('producerStateHits',0),('producerStateHits',True),('producerStateBuilds',None)]:
            bad=copy.deepcopy(e);bad[0][k]=value
            self.assertFalse(evidence(bad,r)['complete'])

    def test_reference_or_no_reuse_is_not_success(self):
        e,r=self.fixture()
        r[1]['producer']['diagnostic']=True
        self.assertFalse(evidence(e,r)['complete'])
        r[1]['producer'].update(diagnostic=False,atlasInputReuses=0)
        self.assertFalse(evidence(e,r)['complete'])


if __name__=='__main__':unittest.main()
