import copy
import unittest
from afw_shared_consumer_batch import evidence


class SharedConsumerTests(unittest.TestCase):
    def fixture(self):
        access=dict(completeAccess=True,predicate=False,streamOutput=False,queryBlocked=False,indirect=False,uavCounters=False,
                    nativeCommandSuppressed=True,allImageWritesCommitted=True,eligibleWriteReceipt=True,authorizedForReplacement=False,
                    resources=[dict(resource=1,read=True,write=True,privateWriteCommitted=True,privateBefore=[0]*8,privateAfter=[1]+[0]*7)])
        return ([dict(event='command', phase=3, state=1, replacementAccess=access)],
            [dict(event='selected_cubemap_replacement', eye=eye, inputRevisions=[1,2], nativeDispatchSuppressed=True,
                  privateInputs=True, sharedOutputs=True) for eye in (0,1)])

    def test_actual_replacement_is_not_net_performance(self):
        r=evidence(*self.fixture()); self.assertTrue(r['complete'])
        for field in ('nativeWorldSuppressed','performanceMeasured','wholePipelineReady'): self.assertFalse(r[field])

    def test_missing_receipts_or_suppression_fails(self):
        e,r=self.fixture(); self.assertFalse(evidence([],r)['complete']); self.assertFalse(evidence(e,[])['complete'])
        self.assertTrue(evidence(e,r[:1])['complete'])  # Intermittent shared update may always fall on one eye.
        for field, value in [('privateInputs',False),('nativeDispatchSuppressed',False),('inputRevisions',[0,1]),('inputRevisions',[True,1])]:
            bad=copy.deepcopy(r);bad[0][field]=value;self.assertFalse(evidence(e,bad)['complete'])

    def test_write_receipt_does_not_authorize_the_whole_command(self):
        e,r=self.fixture(); e[0]['replacementAccess']['authorizedForReplacement']=True
        self.assertFalse(evidence(e,r)['complete'])

    def test_corrupt_or_missing_access_evidence_fails(self):
        e,r=self.fixture()
        for field,value in [('resources',[]),('completeAccess',False),('uavCounters',True),('queryBlocked',None),('nativeCommandSuppressed',False)]:
            bad=copy.deepcopy(e);bad[0]['replacementAccess'][field]=value;self.assertFalse(evidence(bad,r)['complete'])
        bad=copy.deepcopy(e);bad[0]['replacementAccess']['resources'][0]['privateAfter']=[0]*8
        self.assertFalse(evidence(bad,r)['complete'])


if __name__ == '__main__': unittest.main()
