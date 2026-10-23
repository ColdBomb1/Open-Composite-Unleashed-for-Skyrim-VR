import re
import unittest
from afw_runtime_profile_report import fields
from afw_retained_rendering_report import report
from test_afw_retained_rendering_report import fixture

def six_phase():
    inp,old=fixture();lines=[]
    for line in old.splitlines():
        if 'AFW Compare phase=' in line or 'AFW Compare capture ' in line:continue
        f=fields(line)
        if 'phase' not in f:lines.append(line);continue
        for phase in {0:[0],1:[1,2],2:[3,4],3:[5]}[int(f['phase'])]:
            row=re.sub(r'phase=\d+',f'phase={phase}',line)
            if 'phaseFrame' in f and phase!=3:row=re.sub(r'modeFrame=\d+',f"modeFrame={f['phaseFrame']}",row)
            # Distinct costs verify that phase 3 never joins native, or phase 4 queued.
            if 'AFW Work render ' in row and 'stage=game_deferred ' in row:
                scale=2 if phase in (1,4) else 1
                row=row.replace('exclusiveMs=0.25',f'exclusiveMs={.25*scale}').replace('inclusiveMs=0.25',f'inclusiveMs={.25*scale}')
                row=row.replace('cpuExclusiveMs=0.08333333333333333',f'cpuExclusiveMs={.25*scale/3}').replace('cpuInclusiveMs=0.08333333333333333',f'cpuInclusiveMs={.25*scale/3}')
            if 'AFW Work render stage ' in row and 'stage=render ' in row and phase in (1,4):
                row=re.sub(r'exclusiveMs=([0-9.]+)',lambda m:f'exclusiveMs={float(m[1])-.25}',row)
                row=re.sub(r'cpuExclusiveMs=([0-9.]+)',lambda m:f'cpuExclusiveMs={float(m[1])-.25/3}',row)
            lines.append(row)
    for phase,policy in enumerate(['native','dense','queued','queued','dense','native','queued']):
        lines.append(f'AFW Compare phase={phase} mode={"native" if phase in (0,5) else "afw"} complete={int(phase==6)} aborted=0 layout=V90-NDQQDN repair={policy}')
    for phase in (1,2,3,4):lines.append(f'AFW RepairQueue V90 active={int(phase in (2,3))} phase={phase}')
    lines.append('AFW Compare capture records=24 dropped=0 deferred=1 build=V79')
    return inp,'\n'.join(lines)

class SixPhaseRenderingTests(unittest.TestCase):
    def test_world_snapshot_groups_and_conservation(self):
        a,b=six_phase()
        b=b.replace('layout=V90-NDQQDN','layout=V92-NCSSCN')
        b=b.replace('repair=dense','repair=queued world=copied')
        b=b.replace('repair=native','repair=native world=native')
        b='\n'.join(l+' world=shared' if 'AFW Compare phase=' in l and 'world=' not in l else l for l in b.splitlines())
        b=b.replace('active=0','active=1')
        for phase,value in ((1,0),(2,1),(3,1),(4,0)):
            b+=f'\nAFW WorldCache V92 phase={phase} shared={value}\nAFW WorldUI V92 phase={phase} fused={value}'
        r=report(a,b,minimum=1)
        self.assertTrue(r['validAttribution'],r['invalidReasons'])
        self.assertEqual(set(r['modes']),{'native','copied','shared'})
        self.assertEqual(r['modes']['copied'][0]['exclusiveMs']['mean'],.5)
        self.assertEqual(r['modes']['shared'][0]['exclusiveMs']['mean'],.25)
        self.assertEqual(r['modes']['native'][0]['exclusiveMs']['mean'],.25)
    def test_groups_and_conservation(self):
        r=report(*six_phase(),minimum=1)
        self.assertTrue(r['validAttribution'],r['invalidReasons'])
        self.assertEqual(set(r['modes']),{'native','dense','queued'})
        self.assertEqual(r['modes']['dense'][0]['exclusiveMs']['mean'],.5)
        self.assertEqual(r['modes']['queued'][0]['exclusiveMs']['mean'],.25)
        self.assertEqual(r['modes']['native'][0]['exclusiveMs']['mean'],.25)
    def test_missing_last_native(self):
        a,b=six_phase();b='\n'.join(l for l in b.splitlines() if not ('AFW Work render stage ' in l and 'phase=5 ' in l))
        self.assertFalse(report(a,b,minimum=1)['validAttribution'])
    def test_missing_queued_eye(self):
        a,b=six_phase();b=b.replace('phase=3 seq=106 eye=1','phase=3 seq=106 eye=0')
        self.assertFalse(report(a,b,minimum=1)['validAttribution'])
if __name__=='__main__':unittest.main()
