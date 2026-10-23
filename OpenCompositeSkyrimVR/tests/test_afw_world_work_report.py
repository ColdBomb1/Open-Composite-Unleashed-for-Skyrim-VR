import unittest
from unittest.mock import patch
from afw_world_work_report import census_report, world_work_report


def logs():
    a=['AFW WorldWork V2 ready=true capacity=2048 scope=world_draws vegetation=V55 fourth=native_scene_scene_native timing=separate_frames build=V57'];b=[]
    for p in range(5):a.append(f'AFW Attribution phase={p} attempt=1 seq={100+p*100}')
    for phase in range(4):
        for i in range(6):
            seq=100+phase*100+i;eye=i%2;candidate=phase in (1,2)
            a.append(f'AFW WorldWork sample seq={seq} eye={eye} phase={phase} attempt=1 candidate={str(candidate).lower()} scene=true draws=2 rows=1 overflow=0 unknownShaders=0 shaders=20 epoch=25 restored=true trace=false identity=true')
            a.append(f'AFW WorldWork row seq={seq} attempt=1 row=0 vs=10 ps=20 vsBytes=100 psBytes=200 vsBound=1 psBound=1 gs=0 kind=2 stereo={0 if candidate else 1} scene=1 qualified=1 mono={int(candidate)} utility=0 technique=0 target=1000 depthTarget=2000 targets=3000 colors=1 width=64 height=32 format=28 samples=1 mip=0 view=4 depth=1 write=1 comparison=4 stencil=0 blend=0 writeMasks=15 viewportCount=1 viewportX=0 viewportY=0 viewportWidth=64 viewportHeight=32 viewports=4000 scissorCount=0 scissorEnabled=0 scissors=5000 topology=4 draws=2 indexWork={12 if candidate else 24} vertexWork=0 unknown=0 small=2 first=1 last=2')
            a.append(f'AFW SceneEye sample seq={seq} eye={eye} phase={phase+60} attempt=1 candidate={str(candidate).lower()} scene=true')
            b.append(f'AFW Attribution frame seq={seq+20} eye={eye} phase={phase} attempt=1 valid=1')
    return '\n'.join(a),'\n'.join(b)


class WorldWorkTests(unittest.TestCase):
    def test_v1_recovers_only_independent_issued_work(self):
        a,b=logs();a=a.replace('WorldWork V2','WorldWork V1').replace('mono=0','mono=1')
        r=census_report(a,b,1)
        self.assertFalse(r['validCensus']);self.assertFalse(r['validLeaseLabels'])
        self.assertTrue(r['validIssuedWork'],r['issuedWorkInvalidReasons'])
        self.assertIn('Inconsistent actual mono state',r['invalidReasons'])
        self.assertIsNone(r['drawPatterns'][0]['native']['monoDraws'])
        self.assertEqual(r['drawPatterns'][0]['native']['indexWork'],24)
        self.assertEqual(r['drawPatterns'][0]['singleEye']['indexWork'],12)
        for old,new in [('rows=1','rows=2'),('identity=true','identity=false'),('overflow=0','overflow=1'),('stereo=1','stereo=2')]:
            bad=census_report(a.replace(old,new,1),b,1)
            self.assertFalse(bad['validIssuedWork']);self.assertEqual(bad['drawPatterns'],[])

    def test_valid_and_actual_work(self):
        r=census_report(*logs(),1);self.assertTrue(r['validCensus'],r['invalidReasons'])
        self.assertEqual(r['frames'],24);self.assertEqual(len(r['drawPatterns']),1)
        g=r['drawPatterns'][0];self.assertEqual(g['native']['indexWork'],24)
        self.assertEqual(g['singleEye']['indexWork'],12);self.assertEqual(g['singleEye']['monoDraws'],2)

    def test_missing_or_duplicate(self):
        a,b=logs()
        for marker in ('AFW WorldWork sample','AFW WorldWork row'):
            line=next(l for l in a.splitlines() if marker in l)
            for value in ('',line+'\n'+line):
                with self.subTest(marker=marker,value=value):self.assertFalse(census_report(a.replace(line,value,1),b,1)['validCensus'])
        line=b.splitlines()[0]
        self.assertFalse(census_report(a,b+'\n'+line,1)['validCensus'])

    def test_invalid_state_identity_and_counts(self):
        a,b=logs()
        for old,new in [('eye=0','eye=1'),('trace=false','trace=true'),('identity=true','identity=false'),('candidate=false','candidate=true'),('scene=true','scene=false'),('restored=true','restored=false'),('overflow=0','overflow=1'),('unknownShaders=0','unknownShaders=1'),('shaders=20','shaders=0'),('epoch=25','epoch=26'),('rows=1','rows=2'),('draws=2 rows','draws=3 rows'),('first=1','first=0'),('indexWork=24','indexWork=-24'),('stereo=0','stereo=1'),('unknown=0','unknown=1'),('viewportWidth=64','viewportWidth=nan')]:
            with self.subTest(new=new):self.assertFalse(census_report(a.replace(old,new,1),b,1)['validCensus'])

    def test_indirect_is_explicit_unknown(self):
        a,b=logs();a=a.replace('kind=2','kind=4').replace('indexWork=24','indexWork=0').replace('indexWork=12','indexWork=0').replace('unknown=0 small=2','unknown=2 small=0')
        r=census_report(a,b,1);self.assertTrue(r['validCensus'],r['invalidReasons']);self.assertEqual(r['drawPatterns'][0]['singleEye']['unknown'],2)
        self.assertFalse(census_report(a.replace('indexWork=0','indexWork=1',1),b,1)['validCensus'])

    def test_absent_pattern_counts_zero(self):
        a,b=logs();a=a.replace('seq=200 attempt=1 row=0 vs=10','seq=200 attempt=1 row=0 vs=11')
        r=census_report(a,b,1);self.assertTrue(r['validCensus'],r['invalidReasons'])
        rare=next(g for g in r['drawPatterns'] if g['metadata']['vs']=='11')
        self.assertEqual(rare['native']['draws'],0);self.assertAlmostEqual(rare['singleEye']['draws'],2/12)

    def test_restart_discards_previous_attempt(self):
        a,b=logs();old=a.replace('attempt=1','attempt=0');r=census_report(old+'\nAFW Attribution restart attempt=1 reason=discovery\n'+a,b,1)
        self.assertTrue(r['validCensus'],r['invalidReasons'])

    def test_report_requires_independent_validations(self):
        a,b=logs()
        for scene,timing in ((True,True),(False,True),(True,False)):
            with patch('afw_world_work_report.comparison',return_value=dict(validComparison=scene)),patch('afw_world_work_report.attribution_report',return_value=dict(validAttribution=timing,attempt=1,computeShaders=dict(valid=True))):
                r=world_work_report(a,b);self.assertEqual(r['validWorldWork'],scene and timing);self.assertFalse(r['optimizationAdded'])

    def test_census_must_not_overlap_timing(self):
        a,b=logs();self.assertFalse(census_report(a,b.replace('seq=120','seq=100',1),1)['validCensus'])

    def test_wrong_treatment_rejected(self):
        a,b=logs();self.assertFalse(census_report(a.replace('native_scene_scene_native','scene_all_phases'),b,1)['validCensus'])


if __name__=='__main__':unittest.main()
