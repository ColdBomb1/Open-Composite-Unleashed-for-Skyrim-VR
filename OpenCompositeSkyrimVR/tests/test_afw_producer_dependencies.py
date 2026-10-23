import copy
import unittest
from afw_producer_dependencies import evidence, valid_audit


class DependencyTests(unittest.TestCase):
    def fixture(self):
        a=dict(complete=True,authorizedForReplacement=False,failure='',unknownStages=0,draws=1,dispatches=1,operations=1,
               diagnosticReadbackCopies=0,nativeReads=[],nativeWrites=[])
        rows=[dict(event='resource',id=i,kind=3) for i in (1,2,3)]
        rows += [dict(event='producer_boundary_access',boundary=b,frame=10,phase=3,producerAccess=copy.deepcopy(a)) for b in ('begin','final','end')]
        rows += [dict(event='command',frame=10,phase=3,state=4,producerAccess=copy.deepcopy(a),
            replacementAccess=dict(eligibleWriteReceipt=True,resources=[dict(resource=1,read=True,write=True,privateWriteCommitted=True)]))]
        return rows

    def result(self,rows): return evidence(lambda:iter(rows))

    def test_clean_audit_is_not_suppression_or_timing(self):
        r=self.result(self.fixture());self.assertTrue(r['complete']);self.assertEqual(r['candidateImages'],[1])
        self.assertFalse(r['authorizedForReplacement']);self.assertFalse(r['performanceMeasured']);self.assertFalse(r['nativeWorldSuppressed'])

    def test_native_read_survives_frame_boundary(self):
        rows=self.fixture();a=copy.deepcopy(rows[-1]['producerAccess']);a['nativeReads']=[dict(resource=1,count=1)]
        rows.append(dict(event='resource_operation',frame=11,phase=3,operation='CopyResource',source=1,destination=2,producerAccess=a))
        r=self.result(rows);self.assertTrue(r['complete']);self.assertTrue(r['residualNativeReads']);self.assertTrue(r['potentialStaleReads'])

    def test_copy_ancestry_exposes_history_and_unowned_consumer(self):
        rows=self.fixture();rows.append(dict(event='resource_operation',frame=10,phase=3,operation='CopyResource',source=1,destination=2))
        rows.append(dict(event='command',frame=10,phase=3,state=9,producerAccess=copy.deepcopy(rows[-2]['producerAccess']),
            replacementAccess=dict(eligibleWriteReceipt=False,resources=[dict(resource=2,read=True,write=False,privateWriteCommitted=False)])))
        r=self.result(rows);self.assertEqual(r['downstreamImages'],[2]);self.assertEqual(r['unownedNativeConsumers'][0]['resource'],2)
        self.assertFalse(r['downstreamTransfers'][0]['privateTransferAdvanced'])

    def test_shared_input_not_misreported_as_candidate(self):
        rows=self.fixture();rows[-1]['producerAccess']['nativeReads']=[dict(resource=3,count=2)]
        self.assertEqual(self.result(rows)['residualNativeReads'],[])

    def test_replaced_shared_consumer_is_not_counted_as_native_execution(self):
        rows=self.fixture();consumer=copy.deepcopy(rows[-1]);consumer['state']=9
        consumer['replacementAccess'].update(eligibleWriteReceipt=False,nativeCommandSuppressed=True)
        rows.append(consumer)
        self.assertEqual(self.result(rows)['unownedNativeConsumers'],[])

    def test_missing_boundary_or_command_audit_fails(self):
        rows=self.fixture();del rows[-1]['producerAccess'];self.assertFalse(self.result(rows)['complete'])
        rows=self.fixture();rows=[r for r in rows if r.get('boundary')!='end'];self.assertFalse(self.result(rows)['complete'])

    def test_invalid_or_empty_evidence_fails(self):
        self.assertFalse(self.result([])['complete'])
        a=self.fixture()[-1]['producerAccess']
        for key,value in [('complete',False),('unknownStages',1),('authorizedForReplacement',True),('failure','unavailable'),('draws',True),('nativeReads',[dict(resource=0,count=1)])]:
            bad=copy.deepcopy(a);bad[key]=value;self.assertFalse(valid_audit(bad))

    def test_explicit_diagnostic_reads_stay_visible_but_not_production_dependencies(self):
        rows=self.fixture();a=rows[-1]['producerAccess']
        a['diagnosticNativeReads']=[dict(resource=1,count=2)]
        a['qualifiedPrivateStreamDraws']=1;a['readOnlyStagingUnmaps']=1
        r=self.result(rows);self.assertTrue(r['complete']);self.assertEqual(r['residualNativeReads'],[])
        self.assertEqual(r['diagnosticNativeReads'][0]['count'],2)
        a['nativeReads']=[dict(resource=1,count=1)]
        self.assertEqual(self.result(rows)['residualNativeReads'][0]['count'],1)
        for key,value in [('qualifiedPrivateStreamDraws',True),('readOnlyStagingUnmaps',-1),('diagnosticNativeReads',[dict(resource=0,count=1)])]:
            bad=copy.deepcopy(a);bad[key]=value;self.assertFalse(valid_audit(bad))


if __name__=='__main__':unittest.main()
