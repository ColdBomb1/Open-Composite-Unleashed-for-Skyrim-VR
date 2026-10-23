import unittest
from afw_render_pass_report import report,ALL
from afw_runtime_profile_report import fields
from test_afw_performance_compare_report import fixture
from test_afw_submission_diagnostics_report import diagnostic_fixture

def render_fixture():
    inp,_=fixture('V76');back=diagnostic_fixture().replace('build=V74','build=V76')
    extra=[]
    for line in back.splitlines():
        if 'AFW Work frame ' not in line:continue
        f=fields(line);render=float(f['renderMs']);pacing=float(f['pacingMs'])
        values={s:0.0 for s in ALL};values.update(render=render-pacing-2,pacing=pacing,game_depth=1,game_world=.75,game_deferred=.25)
        for s in ALL:
            inclusive=render if s=='render' else 1 if s=='game_world' else values[s]
            calls=1 if s in ('game_depth','game_world','game_deferred') else 0
            extra.append(f"AFW Work render stage phase={f['phase']} seq={f['seq']} eye={f['eye']} stage={s} exclusiveMs={values[s]} inclusiveMs={inclusive} calls={calls} cpuExclusiveMs={values[s]/3} cpuInclusiveMs={inclusive/3}")
    for eye in (0,1):extra.append(f'AFW native world V75 eye={eye} specialized=1')
    return inp,back+'\n'+'\n'.join(extra)

class RenderPassTests(unittest.TestCase):
    def test_separate_nested_costs(self):
        r=report(*render_fixture(),minimum=1);self.assertTrue(r['validAttribution'],r['invalidReasons'])
        self.assertEqual(r['modes']['afw']['stages']['game_world']['inclusiveMs']['mean'],1)
        self.assertEqual(r['modes']['afw']['stages']['game_world']['exclusiveMs']['mean'],.75)
        self.assertEqual(r['modes']['native']['stages']['game_burley']['observedSamples'],0)
    def reject(self,change):
        a,b=render_fixture();self.assertFalse(report(a,change(b),minimum=1)['validAttribution'])
    def test_missing_stage(self):self.reject(lambda b:b.replace('stage=game_world','stage=unknown',1))
    def test_unbalanced(self):self.reject(lambda b:b.replace('stage=game_depth exclusiveMs=1','stage=game_depth exclusiveMs=2',1))
    def test_nonfinite(self):self.reject(lambda b:b.replace('stage=game_depth exclusiveMs=1','stage=game_depth exclusiveMs=nan',1))
    def test_missing_world(self):self.reject(lambda b:b.replace('inclusiveMs=1 calls=1','inclusiveMs=1 calls=0'))
    def test_missing_phase(self):self.reject(lambda b:'\n'.join(l for l in b.splitlines() if not ('AFW Work render stage' in l and 'phase=2 ' in l)))
    def test_duplicate(self):self.reject(lambda b:b+'\n'+next(l for l in b.splitlines() if 'AFW Work render stage' in l))
    def test_cpu_conservation(self):self.reject(lambda b:b.replace('cpuExclusiveMs=0.3333333333333333','cpuExclusiveMs=1',1))
    def test_invalid_baseline(self):self.reject(lambda b:b.replace('complete=1','complete=0'))
    def test_not_excluded(self):self.reject(lambda b:b.replace('excludedFromTiming=1','excludedFromTiming=0',1))
    def test_unknown_build(self):self.reject(lambda b:b.replace('build=V76','build=V75'))

if __name__=='__main__':unittest.main()
