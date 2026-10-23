import unittest
from afw_draw_cost_report import report
from afw_runtime_profile_report import fields
from test_afw_retained_rendering_report import fixture as retained_fixture


def fixture():
    a,b=retained_fixture();extra=[];count=0
    for line in b.splitlines():
        if 'AFW Work frame ' not in line:continue
        f=fields(line);key=f"phase={f['phase']} seq={f['seq']} eye={f['eye']}";count+=1
        # Move one existing child's exclusive cost into a nested draw scope;
        # endpoint totals stay fixed and both stage/detail conservation apply.
        extra.append(f'AFW Work render stage {key} stage=game_draws exclusiveMs=0.25 inclusiveMs=0.25 calls=1 cpuExclusiveMs={.25/3} cpuInclusiveMs={.25/3}')
        extra.append(f'AFW Work render detail {key} stage=game_draws id=1 exclusiveMs=0.25 calls=1 cpuExclusiveMs={.25/3}')
    lines=[]
    for line in b.splitlines():
        if 'AFW Work render stage ' in line and 'stage=game_deferred ' in line:
            line=line.replace('exclusiveMs=0.25','exclusiveMs=0').replace(f'cpuExclusiveMs={.25/3}','cpuExclusiveMs=0')
        if 'AFW Work render detail ' in line and 'stage=game_deferred ' in line:
            line=line.replace('exclusiveMs=0.25','exclusiveMs=0').replace(f'cpuExclusiveMs={.25/3}','cpuExclusiveMs=0')
        lines.append(line)
    a+='\nAFW DrawObject V84 id=1 kind=1 name=LightingVS width=0 height=0 format=0 bind=0'
    a+='\nAFW DrawObject V84 id=2 kind=2 name=LightingPS width=0 height=0 format=0 bind=0'
    a+='\nAFW DrawObject V84 id=3 kind=4 name=MAIN width=5156 height=2578 format=26 bind=168'
    a+=f'\nAFW DrawCall V84 id=1 kind=0 vs=1 ps=2 gs=0 rt=3 ds=0 observed={count} elements={count*3} instances={count} indirect=0'
    a+=f'\nAFW DrawLedger V84 objects=3 draws=1 events={count} failures=0 complete=1'
    return a,'\n'.join(lines+extra)


class DrawReportTests(unittest.TestCase):
    def test_valid(self):
        r=report(*fixture(),minimum=1);self.assertTrue(r['validAttribution'],r['invalidReasons'])
        d=r['modes']['afw'][0];self.assertEqual(d['exclusiveMs']['mean'],.25)
        self.assertEqual(d['objects']['rt']['width'],'5156');self.assertTrue(d['shaderNamesKnown'])
    def reject(self,edit):
        a,b=edit(*fixture());r=report(a,b,minimum=1);self.assertFalse(r['validAttribution'],r['invalidReasons'])
    def test_missing_ledger(self):self.reject(lambda a,b:(a.rsplit('\n',1)[0],b))
    def test_collector_failure(self):self.reject(lambda a,b:(a.replace('failures=0','failures=1'),b))
    def test_missing_object(self):self.reject(lambda a,b:(a.replace('ps=2','ps=44'),b))
    def test_wrong_kind(self):self.reject(lambda a,b:(a.replace('vs=1','vs=2'),b))
    def test_event_count(self):self.reject(lambda a,b:(a.replace('events=8','events=99'),b))
    def test_timed_count(self):self.reject(lambda a,b:(a,b.replace('id=1 exclusiveMs=0.25 calls=1','id=1 exclusiveMs=0.25 calls=2',1)))
    def test_missing_timing(self):self.reject(lambda a,b:(a,'\n'.join(l for l in b.splitlines() if not ('render detail' in l and 'game_draws' in l))))
    def test_unknown_name_is_explicit(self):
        a,b=fixture();r=report(a.replace('name=LightingPS','name=unnamed'),b,minimum=1)
        self.assertTrue(r['validAttribution'],r['invalidReasons']);self.assertFalse(r['modes']['afw'][0]['shaderNamesKnown'])
    def test_null_ps_is_explicit(self):
        a,b=fixture();r=report(a.replace('ps=2','ps=0'),b,minimum=1)
        self.assertTrue(r['validAttribution'],r['invalidReasons']);self.assertIn('none',r['modes']['afw'][0]['label'])
    def test_indirect_count(self):self.reject(lambda a,b:(a.replace('kind=0 vs=','kind=4 vs='),b))
    def test_ordinary_samples_remain_clean(self):
        a,b=fixture();self.assertFalse(any('game_draws' in x for x in b.splitlines() if 'AFW Compare' in x))

if __name__=='__main__':unittest.main()
