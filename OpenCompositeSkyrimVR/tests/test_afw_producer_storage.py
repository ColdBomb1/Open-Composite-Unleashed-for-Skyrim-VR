import unittest
from afw_producer_storage import storage_evidence


def rows():
    result=[('run',dict(event='header',reusableProducerStorage=True))]
    for i in range(4):
        result += [('run',dict(event='frame_end',frame=i,colorFrame=True)),('run',dict(event='depth_stream_end',frame=i,
            report=dict(producerStorage=dict(enabled=True,allocations=40+i,reuses=i*35,rejections=0,images=40+i,pinned=35,bytes=1500000000,continuousProducer=False,performanceMeasured=False))))]
    return result


class ProducerEvidence(unittest.TestCase):
    def test_complete(self):self.assertTrue(storage_evidence(rows())['complete'])
    def test_reject_inactive_failed_or_unbounded(self):
        for key,value in [('enabled',False),('rejections',1),('allocations',0),('images',193),('bytes',4*1024**3),('pinned',500),('continuousProducer',True)]:
            r=rows();r[-1][1]['report']['producerStorage'][key]=value;self.assertFalse(storage_evidence(r)['complete'])
        self.assertFalse(storage_evidence(rows()[:-2])['complete'])
    def test_reject_no_reuse(self):
        r=rows()
        for _,v in r:
            if 'report' in v:v['report']['producerStorage']['reuses']=0
        self.assertFalse(storage_evidence(r)['complete'])
    def test_reject_duplicate_or_reset_frame_evidence(self):
        r=rows();r[-1][1]['frame']=0;self.assertFalse(storage_evidence(r)['complete'])
        r=rows();r[-3][1]['report']['producerStorage']['reuses']=0;self.assertFalse(storage_evidence(r)['complete'])


if __name__=='__main__':unittest.main()
