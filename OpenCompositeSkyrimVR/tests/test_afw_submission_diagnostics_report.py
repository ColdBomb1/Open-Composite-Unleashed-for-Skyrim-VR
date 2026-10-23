import re
import unittest
from afw_submission_diagnostics_report import report, COUNTERS
from afw_runtime_profile_report import fields
from test_afw_performance_compare_report import fixture

def diagnostic_fixture():
    _,source=fixture('V74');lines=[]
    for line in source.splitlines():
        if 'AFW Compare capture ' in line:continue
        if 'AFW Compare frame ' in line:
            f=fields(line);age=65+int(f['seq'])*5
            line+=f" phaseFrame={age} modeFrame={age+(700 if f['phase']=='2' else 0)}"
            lines.append(line)
            cpu=line.replace('AFW Compare frame ','AFW Compare cpu frame ')
            cpu=re.sub(r'(renderMs|totalMs|pacingMs)=([0-9.]+)',lambda m:m[1]+'='+str(float(m[2])/3),cpu)
            lines.append(cpu)
            w=line.replace('AFW Compare frame ','AFW Work frame ')+ ' countersValid=1 excludedFromTiming=1'
            lines.extend((w,cpu.replace('AFW Compare cpu','AFW Work cpu')))
            for interval in ('render','compositor'):
                lines.append(f"AFW Work counters phase={f['phase']} seq={f['seq']} eye={f['eye']} interval={interval} "+' '.join(name+'=100' for name in COUNTERS))
        elif 'AFW Compare stage ' in line:
            lines.append(line)
            cpu=line.replace('AFW Compare stage','AFW Compare cpu stage')
            cpu=re.sub(r'(exclusiveMs|inclusiveMs)=([0-9.]+)',lambda m:m[1]+'='+str(float(m[2])/3),cpu)
            lines.extend((cpu,cpu.replace('AFW Compare cpu','AFW Work cpu')))
        else:lines.append(line)
    lines=[re.sub(r'seq=(\d+)',lambda m:'seq='+str(int(m[1])+100),l) if 'AFW Work ' in l else l for l in lines]
    return '\n'.join(lines)+'\nAFW Compare capture records=16 dropped=0 deferred=1 build=V74\n'

class DiagnosticsTests(unittest.TestCase):
    def test_six_phase_repair_schedule(self):
        source=diagnostic_fixture();lines=[]
        for line in source.splitlines():
            if 'AFW Compare capture ' in line or 'AFW Compare phase=' in line:continue
            f=fields(line)
            if 'phase' not in f:lines.append(line);continue
            for phase in {0:[0],1:[1,2],2:[3,4],3:[5]}[int(f['phase'])]:
                row=re.sub(r'phase=\d+',f'phase={phase}',line)
                if 'phaseFrame' in f and phase!=3:row=re.sub(r'modeFrame=\d+',f"modeFrame={f['phaseFrame']}",row)
                lines.append(row)
        lines+=['AFW Compare phase=6 layout=V90-NDQQDN complete=1',
                'AFW Compare capture records=24 dropped=0 deferred=1 build=V74']
        log='\n'.join(lines);r=report(log)
        self.assertTrue(r['validDiagnostics'],r['invalidReasons']);self.assertEqual(set(r['phases']),set('012345'))
        self.assertGreater(r['phases']['3']['quarters'][0]['firstModeFrame'],700)
        self.assertLess(r['phases']['4']['quarters'][0]['firstModeFrame'],700)
        world=report(log.replace('layout=V90-NDQQDN','layout=V92-NCSSCN'))
        self.assertEqual(world,r)
        self.assertFalse(report(log.replace('layout=V90-NDQQDN','layout=ABBA'))['validDiagnostics'])
        self.assertFalse(report(log.replace('phase=5','phase=9'))['validDiagnostics'])
    def test_work_child_inside_pacing(self):
        lines=diagnostic_fixture().splitlines();changed=[]
        cpu_frames={tuple(fields(l)[x] for x in ('phase','seq','eye')):fields(l) for l in lines if 'AFW Work cpu frame ' in l}
        for line in lines:
            if 'AFW Work cpu stage ' in line:
                f=fields(line)
                if f['stage'] in ('render','pacing'):
                    value=float(f['exclusiveMs'])+(.01 if f['stage']=='render' else -.01)
                    line=re.sub(r'exclusiveMs=[0-9.]+',f'exclusiveMs={value}',line)
                    if f['stage']=='render':
                        render=cpu_frames[tuple(f[x] for x in ('phase','seq','eye'))]['renderMs']
                        line=re.sub(r'inclusiveMs=[0-9.]+',f'inclusiveMs={render}',line)
            changed.append(line)
        r=report('\n'.join(changed));self.assertTrue(r['validDiagnostics'],r['invalidReasons'])
        bad='\n'.join(l.replace('stage=pacing','stage=unknown') if 'AFW Work cpu stage ' in l else l for l in changed)
        self.assertFalse(report(bad)['validDiagnostics'])
    def test_v76_preserves_core_diagnostic_schema(self):
        old=diagnostic_fixture();new=old.replace('build=V74','build=V76')
        self.assertEqual(report(old),report(new))
    def test_v75_and_mixed_build_rejection(self):
        old=diagnostic_fixture();new=old.replace('build=V74','build=V75')
        self.assertEqual(report(old),report(new))
        self.assertFalse(report(new.replace('build=V75','build=V74',1))['validDiagnostics'])
        self.assertFalse(report(new.replace('build=V75','build=V99'))['validDiagnostics'])
    def test_complete_and_phase_ages(self):
        r=report(diagnostic_fixture());self.assertTrue(r['validDiagnostics'],r['invalidReasons'])
        self.assertEqual(r['phases']['1']['metrics']['gpuTotalMs']['mean'],9)
        self.assertEqual(r['phases']['1']['metrics']['cpuTotalMs']['mean'],3)
        self.assertGreater(r['phases']['2']['quarters'][0]['firstModeFrame'],700)
        self.assertEqual(r['workCounters']['1']['0']['intervals']['render']['cs']['mean'],100)
    def test_counter_timing_overlap(self):
        s=diagnostic_fixture().replace('seq=101','seq=1')
        self.assertFalse(report(s)['validDiagnostics'])
    def test_missing_cpu(self):self.assertFalse(report(diagnostic_fixture().replace('AFW Compare cpu frame','ignored'))['validDiagnostics'])
    def test_duplicate_cpu(self):
        s=diagnostic_fixture();line=next(l for l in s.splitlines() if 'AFW Compare cpu frame' in l)
        self.assertFalse(report(s+'\n'+line)['validDiagnostics'])
    def test_nan_cpu(self):self.assertFalse(report(diagnostic_fixture().replace('renderMs=4.0','renderMs=nan',1))['validDiagnostics'])
    def test_cpu_sum(self):self.assertFalse(report(diagnostic_fixture().replace('totalMs=4.333333333333333','totalMs=5',1))['validDiagnostics'])
    def test_missing_interval(self):self.assertFalse(report(diagnostic_fixture().replace('interval=render','interval=unknown',1))['validDiagnostics'])
    def test_negative_counter(self):self.assertFalse(report(diagnostic_fixture().replace('cs=100','cs=-1',1))['validDiagnostics'])
    def test_counter_not_excluded(self):self.assertFalse(report(diagnostic_fixture().replace('excludedFromTiming=1','excludedFromTiming=0',1))['validDiagnostics'])
    def test_missing_receipt(self):self.assertFalse(report(diagnostic_fixture().replace('AFW Compare capture','ignored'))['validDiagnostics'])
    def test_age_before_settle(self):self.assertFalse(report(diagnostic_fixture().replace('phaseFrame=70','phaseFrame=1',1))['validDiagnostics'])
    def test_mode_age_reset(self):self.assertFalse(report(diagnostic_fixture().replace('modeFrame=70','modeFrame=1',1))['validDiagnostics'])
    def test_missing_counter_coverage(self):
        s=diagnostic_fixture();s='\n'.join(l for l in s.splitlines() if not ('AFW Work counters' in l and 'phase=1' in l))
        self.assertFalse(report(s)['validDiagnostics'])
if __name__=='__main__':unittest.main()
