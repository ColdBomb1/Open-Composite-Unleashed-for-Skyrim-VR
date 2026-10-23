import re
import unittest
from afw_repair_comparison_report import repair_report
from test_afw_performance_compare_report import fixture

def six():
    inp,old=fixture('V76');inp=inp.replace('RenderPass V76','RenderPass V79');old=old.replace('build=V76','build=V79')
    lines=[]
    for line in old.splitlines():
        if 'AFW Compare capture ' in line or 'AFW Compare phase=' in line:continue
        m=re.search(r'phase=(\d+)',line)
        if not m:lines.append(line);continue
        phase=int(m[1]);targets={0:[0],1:[1,2],2:[3,4],3:[5]}[phase]
        for target in targets:lines.append(re.sub(r'phase=\d+',f'phase={target}',line))
    for n,policy in enumerate(['native','dense','queued','queued','dense','native','queued']):
        lines.append(f'AFW Compare phase={n} mode=afw complete={int(n==6)} aborted=0 build=V79 layout=V90-NDQQDN repair={policy}')
    lines+=['AFW RepairQueue V90 eye=0 active=0 phase=1','AFW RepairQueue V90 eye=1 active=1 phase=2',
            'AFW RepairQueue V90 eye=0 active=1 phase=3','AFW RepairQueue V90 eye=1 active=0 phase=4',
            'AFW Compare capture records=12 dropped=0 deferred=1 build=V79']
    return inp,'\n'.join(lines)

class RepairReportTests(unittest.TestCase):
    def test_equal_modes(self):
        r=repair_report(*six(),minimum=1);self.assertTrue(r['validComparison'],r);self.assertEqual(r['incrementalSavedMs'],0)
        self.assertTrue(r['stablePhaseMeans']);self.assertEqual(r['queued']['netSavedMs'],2)
    def test_missing_phase(self):
        a,b=six();self.assertFalse(repair_report(a,b.replace('phase=3','phase=9'),1)['validComparison'])
    def test_dropped_capture(self):
        a,b=six();self.assertFalse(repair_report(a,b.replace('records=12','records=11'),1)['validComparison'])
    def test_execution_not_only_request(self):
        a,b=six();self.assertFalse(repair_report(a,b.replace('active=1','active=0'),1)['validComparison'])
    def test_incomplete_pipeline(self):
        a,b=six();self.assertFalse(repair_report(a,b.replace('calls=2','calls=1'),1)['validComparison'])
    def test_abort(self):
        a,b=six();self.assertFalse(repair_report(a,b.replace('aborted=0','aborted=1',1),1)['validComparison'])
if __name__=='__main__':unittest.main()
