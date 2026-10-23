import unittest
from test_afw_repair_comparison_report import six
from afw_world_comparison_report import world_report

def world_fixture():
    a,b=six();lines=[]
    for line in b.splitlines():
        if 'AFW Compare phase=' in line:
            for before,after in [('repair=dense','repair=queued world=copied'),('repair=native','repair=native world=native')]:
                line=line.replace(before,after)
            if 'world=' not in line:line+=' world=shared'
            line=line.replace('V90-NDQQDN','V92-NCSSCN')
        if 'AFW RepairQueue V90 ' in line:line=line.replace('active=0','active=1')
        lines.append(line)
    for phase,value in [(1,0),(2,1),(3,1),(4,0)]:
        lines += [f'AFW WorldCache V92 phase={phase} shared={value}',f'AFW WorldUI V92 phase={phase} fused={value}']
    return a,'\n'.join(lines)

class WorldComparisonTests(unittest.TestCase):
    def test_equal_routes_and_native(self):
        r=world_report(*world_fixture(),minimum=1)
        self.assertTrue(r['validComparison'],r);self.assertEqual(r['incrementalSavedMs'],0)
        self.assertEqual(r['shared']['netSavedMs'],2);self.assertTrue(r['stablePhaseMeans'])
    def test_must_not_change_repair_algorithm(self):
        a,b=world_fixture();self.assertFalse(world_report(a,b.replace('active=1','active=0'),1)['validComparison'])
    def test_safety_fallback_is_reported_without_discarding_timings(self):
        a,b=world_fixture();baseline=world_report(a,b,1)
        r=world_report(a,b+'\nAFW RepairQueue V90 eye=0 active=0 phase=1',1)
        self.assertTrue(r['validComparison'],r)
        self.assertFalse(r['exclusivelyQueuedReceipts'])
        self.assertEqual(r['repairExecution']['1'],['0','1'])
        self.assertIn('unverified',r['executionWarnings'][0])
        for mode in ('copied','shared'):
            self.assertEqual(r[mode],baseline[mode])
    def test_unknown_execution_state_rejected(self):
        a,b=world_fixture()
        self.assertFalse(world_report(a,b+'\nAFW RepairQueue V90 active=2 phase=1',1)['validComparison'])
    def test_missing_cache_execution(self):
        a,b=world_fixture();self.assertFalse(world_report(a,b.replace('shared=1','shared=0'),1)['validComparison'])
    def test_missing_fused_execution(self):
        a,b=world_fixture();self.assertFalse(world_report(a,b.replace('fused=1','fused=0'),1)['validComparison'])
    def test_wrong_schedule(self):
        a,b=world_fixture();self.assertFalse(world_report(a,b.replace('world=copied','world=shared'),1)['validComparison'])
    def test_dropped_samples(self):
        a,b=world_fixture();self.assertFalse(world_report(a,b.replace('dropped=0','dropped=1'),1)['validComparison'])

if __name__=='__main__':unittest.main()
