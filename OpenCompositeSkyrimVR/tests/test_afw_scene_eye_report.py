import unittest
from unittest.mock import patch
from afw_scene_eye_report import comparison
from afw_engine_eye_report import fields


def fixture():
    lines=['AFW SceneEye V1 requested=1 ready=true',
           'AFW SceneCompare V1 order=V45_scene_scene_V45',
           'AFW EngineEye phase=0 attempt=1']
    gpu=[]
    for p in range(5):
        lines.append(f'AFW SceneCompare phase={p} scene={str(p in (1,2)).lower()} attempt=2 beginTickMs={10000+1000*p} taggedVS=70 taggedPS=800')
        if p==4:break
        for j in range(20):
            tick=10200+1000*p+(j//2)*25 # legitimate coarse-clock collisions
            render=7.0-(.2 if p in (1,2) else 0)+p*.01
            gpu.append(f'AFW Isolation gpu beginTickMs={tick} renderMs={render} submitMs=0.1 totalMs={render+.1}')
            lines.append(f'AFW EngineEye appGpu serial={p*100+j+1} beginTickMs={tick} gpuMs={render+.1}')
        for eye in (0,1):
            for j in range(6):
                lines.append(f'AFW EngineEye sample seq={(20+p)*256+j*2+eye} phase={20+p} eye={eye} candidate=true worldCpuMs=1.5 iaVertices=10000 iaPrimitives=3333 vs=6000 gs=0 ps={13000 if p in (1,2) else 10000} eligible=100 mono=100 confirmedMono=100')
                for k in ('Deferred','Burley'):
                    lines.append(f'AFW {k}Eye sample phase={20+p} eye={eye} attempt=2 ready=true candidate=true rejected=0 taggedCS=1 qualified=1 reduced=1 seen=1 nativeGroups=200 issuedGroups=100')
                lines.append(f'AFW ShadowEye sample phase={20+p} eye={eye} attempt=2 ready=true candidate=true rejected=0 taggedCS=2 qualified=2 seen=2 skipped=1 syncFallback=0')
    for p in (0,1,2,3,20,21,22,23):
        active=p<4 or p in (21,22);mono=p in (1,2,21,22)
        for eye in (0,1):
            for j in range(6):
                lines.append(f'AFW SceneEye sample seq={p*256+j*2+eye} phase={p} eye={eye} attempt={1 if p<4 else 2} scene={str(active).lower()} pre={int(active)} post={int(active)} rejected=0 flushes={120 if active else 0} qualified={100 if active else 0} retained={20 if active else 0} mono={100 if mono else 0} confirmed={100 if mono else 0} transitions={2 if mono else 0} indexed={100 if mono else 0} instanced=0')
    return '\n'.join(lines),'\n'.join(gpu)

def fixture_v2():
    source,backend=fixture()
    source=source.replace('SceneEye V1','SceneEye V2')
    lines=source.splitlines()+['AFW SceneCoverage V1 order=native_scene_scene_native']
    for p in range(5):
        mono=p in (1,2)
        lines.append(f'AFW SceneCoverage phase={p} candidate={str(mono).lower()} attempt=3 beginTickMs={15000+1000*p} taggedVS=70 taggedPS=800 separate_from_benchmark=1')
        if p==4:break
        for eye in (0,1):
            for j in range(6):
                lines.append(f'AFW SceneEye sample seq={(40+p)*256+j*2+eye} phase={40+p} eye={eye} attempt=3 scene=true pre=1 post=1 rejected=0 flushes=120 qualified=100 retained=20 mono={100 if mono else 0} confirmed={100 if mono else 0} transitions={2 if mono else 0} indexed={100 if mono else 0} instanced=0')
    for line in list(lines):
        if 'SceneEye sample ' not in line:continue
        s=fields(line);p=int(s['phase']);active=s['scene']=='true'
        mono=p in (1,2,21,22,41,42);candidate=mono or p in (20,23)
        lines.append(f"AFW SceneCoverage sample seq={s['seq']} phase={p} eye={s['eye']} attempt={s['attempt']} candidate={str(candidate).lower()} scene={s['scene']} outsideEligible={5 if active else 0} outsideMono={5 if mono else 0} outsideConfirmed={5 if mono else 0} bindingRepairs=0 stateFailures=0 entryLighting={100 if p>=40 else 0} entryEffect=0 entryWater=0 entrySky=0 lostLighting={2 if p>=40 else 0} lostEffect=0 lostWater=0 lostSky=0 lateSupported=0")
    return '\n'.join(lines),backend


class SceneReportTests(unittest.TestCase):
    def native_fixture(self):
        source,backend=fixture_v2()
        source=source.replace('AFW SceneEye V2 requested=1 ready=true','AFW SceneEye V2 requested=1 ready=true native_regions=guarded')
        lines=source.splitlines()
        for line in list(lines):
            if 'AFW SceneEye sample ' not in line:continue
            s=fields(line);p=int(s['phase']);active=s['scene']=='true';mono=p in (1,2,21,22,41,42)
            lines.append(f"AFW NativeScene sample seq={s['seq']} eye={s['eye']} phase={p} attempt={s['attempt']} scene={s['scene']} pre={int(active)} post={int(active)} releasedPre={int(mono)} releasedPost={int(mono)} restoredPre={int(active)} restoredPost={int(active)}")
        return '\n'.join(lines),backend

    def test_native_regions_restore(self):
        r=self.report(*self.native_fixture())
        self.assertTrue(r['validComparison'],r['invalidReasons'])
        self.assertEqual(r['nativeRegionDetails']['41/0']['releasedPost']['mean'],1)

    def test_native_regions_missing_or_duplicate_receipt(self):
        source,backend=self.native_fixture()
        receipt=next(l for l in source.splitlines() if 'AFW NativeScene sample ' in l)
        for replacement in ('',receipt+'\n'+receipt):
            self.assertFalse(self.report(source.replace(receipt,replacement),backend)['validComparison'])

    def test_native_region_stale_restore_and_baseline_release(self):
        source,backend=self.native_fixture()
        for a,b in (('restoredPost=1','restoredPost=0'),('releasedPre=0','releasedPre=1')):
            self.assertFalse(self.report(source.replace(a,b),backend)['validComparison'])

    def test_first_frame_failure_reports_cause(self):
        fault='AFW EngineEye unexpected failure reason=scene_binding_entries bindingReason=patch_changed; disabling experiment'
        result=comparison(fault,'')
        self.assertFalse(result['validComparison'])
        self.assertIn(fault,result['invalidReasons'])

    def test_restart_cannot_clear_runtime_failure(self):
        source,backend=fixture()
        fault='AFW EngineEye unexpected failure reason=draw_setup_attach; disabling experiment'
        result=self.report(fault+'\nAFW SceneCompare restart attempt=2\n'+source,backend)
        self.assertFalse(result['validComparison'])
        self.assertIn(fault,result['invalidReasons'])

    def report(self, source=None, backend=None, primary=True):
        a,b=fixture()
        with patch('afw_scene_eye_report.isolation_report',return_value={'validComparison':primary}):
            return comparison(a if source is None else source,b if backend is None else backend)

    def test_matched_drift_cancellation_and_shared_ticks(self):
        r=self.report();self.assertTrue(r['validComparison'],r['invalidReasons'])
        self.assertAlmostEqual(r['matchedComparison']['renderMs']['savedMs'],.2)
        self.assertEqual(r['coverage']['21/0']['instanced']['mean'],0) # no claim of exercised instancing
        self.assertEqual(r['matchedWork']['ps']['changePercent'],30) # expose regression despite faster GPU timing
        self.assertEqual(r['matchedWork']['vs']['change'],0)
        self.assertIsNone(r['matchedWork']['gs']['changePercent']) # zero baseline is not a percentage

    def test_work_comparison_weights_eyes_equally(self):
        source=fixture()[0]
        extra=next(l for l in source.splitlines() if 'EngineEye sample ' in l and 'phase=21 eye=0' in l)
        witness=next(l for l in source.splitlines() if 'SceneEye sample seq=5376 ' in l)
        source+='\n'+extra.replace('seq=5376','seq=999').replace('ps=13000','ps=20000')+'\n'+witness.replace('seq=5376','seq=999')
        r=self.report(source)
        self.assertTrue(r['validComparison'],r['invalidReasons'])
        self.assertEqual(r['matchedWork']['ps']['scene'],13250) # 14k eye contributes one quarter

    def test_pipeline_attempt_must_match(self):
        source=fixture()[0].replace('phase=21 eye=0 attempt=2 scene=true','phase=21 eye=0 attempt=3 scene=true')
        self.assertFalse(self.report(source)['validComparison'])

    def test_pipeline_needs_corresponding_scene_frame(self):
        source=fixture()[0].replace('EngineEye sample seq=5376','EngineEye sample seq=999')
        self.assertFalse(self.report(source)['validComparison'])

    def test_duplicate_pipeline_receipt_rejected(self):
        source=fixture()[0]
        extra=next(l for l in source.splitlines() if 'EngineEye sample ' in l and 'phase=21 eye=0' in l)
        self.assertFalse(self.report(source+'\n'+extra)['validComparison'])

    def test_missing_or_nonfinite_work_rejected(self):
        for replacement in ('','worldCpuMs=nan','worldCpuMs=-1'):
            with self.subTest(replacement=replacement):
                self.assertFalse(self.report(fixture()[0].replace('worldCpuMs=1.5',replacement))['validComparison'])

    def test_missing_pre_phase_rejects_scope_claim(self):
        self.assertFalse(self.report(fixture()[0].replace('pre=1','pre=0'))['validComparison'])

    def test_baseline_cannot_accidentally_use_scene(self):
        self.assertFalse(self.report(fixture()[0].replace('phase=20 eye=0 attempt=2 scene=false','phase=20 eye=0 attempt=2 scene=true'))['validComparison'])

    def test_unconfirmed_mono_rejected(self):
        self.assertFalse(self.report(fixture()[0].replace('confirmed=100','confirmed=0'))['validComparison'])

    def test_missing_end_rejected(self):
        source='\n'.join(l for l in fixture()[0].splitlines() if 'SceneCompare phase=4' not in l)
        self.assertFalse(self.report(source)['validComparison'])

    def test_gpu_must_match_published_sample(self):
        self.assertFalse(self.report(backend=fixture()[1].replace('renderMs=7.0','renderMs=6.0'))['validComparison'])

    def test_changed_compute_policy_rejected(self):
        self.assertFalse(self.report(fixture()[0].replace('skipped=1','skipped=0'))['validComparison'])

    def test_invalid_primary_not_hidden(self):
        self.assertFalse(self.report(primary=False)['validComparison'])

    def test_v2_complete_audit_and_fallback_coverage(self):
        a,b=fixture_v2();r=self.report(a,b)
        self.assertTrue(r['validComparison'],r['invalidReasons'])
        self.assertEqual(r['sceneVersion'],2)
        self.assertEqual(r['coverageDetails']['41/0']['outsideConfirmed']['mean'],5)
        self.assertEqual(r['coverageDetails']['41/0']['lostLighting']['mean'],2)

    def test_v2_incomplete_audit_rejected(self):
        a,b=fixture_v2();a='\n'.join(l for l in a.splitlines() if 'SceneCoverage phase=4 ' not in l)
        self.assertFalse(self.report(a,b)['validComparison'])

    def test_v2_state_failure_rejected(self):
        a,b=fixture_v2();self.assertFalse(self.report(a.replace('stateFailures=0','stateFailures=1'),b)['validComparison'])

    def test_v2_unconfirmed_outside_draw_rejected(self):
        a,b=fixture_v2();self.assertFalse(self.report(a.replace('outsideConfirmed=5','outsideConfirmed=4'),b)['validComparison'])

    def test_v2_detailed_audit_cannot_contaminate_benchmark(self):
        a,b=fixture_v2();self.assertFalse(self.report(a.replace('entryLighting=0','entryLighting=1'),b)['validComparison'])

    def test_v2_audit_must_follow_matched_comparison(self):
        a,b=fixture_v2();self.assertFalse(self.report(a.replace('beginTickMs=15000','beginTickMs=13500'),b)['validComparison'])

    def test_v2_missing_detailed_receipt_rejected(self):
        a,b=fixture_v2();a='\n'.join(l for l in a.splitlines() if 'SceneCoverage sample seq=10496 ' not in l)
        self.assertFalse(self.report(a,b)['validComparison'])


if __name__=='__main__':unittest.main()
