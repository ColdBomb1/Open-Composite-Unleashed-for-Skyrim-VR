"""Reject incomplete, fallback, mismatched-domain and unbalanced comparisons."""
import copy
import unittest
from afw_direct_stereo_benchmark import summarize


class ComparisonTests(unittest.TestCase):
    def setUp(self):
        self.run = dict(kind='direct_render_and_warp_comparison', phase=6, epoch=1,
                        projectionStable=True, submitStable=True, error='', warp=dict(failure=''), samples=[])
        for phase, elapsed in enumerate((25., 15., 18., 18., 15., 25.)):
            for index in range(80):
                self.run['samples'].append(dict(phase=phase, eye=index % 2, width=7294, height=3647,
                    epoch=1, valid=True, settled=True, error=0, reduced=phase in (1, 2, 3, 4),
                    gpuToSubmitMs=elapsed, gpuWithSubmitMs=elapsed, cpuToSubmitMs=5., cpuWithSubmitMs=6.,
                    counts=dict(replaced=3000 if phase in (1, 2, 3, 4) else 0,
                                postReplaced=11 if phase in (1, 2, 3, 4) else 0,
                                warpCompleted=int(phase in (2, 3)), warpFailed=0)))

    def test_net_and_cost(self):
        result = summarize(self.run)
        self.assertTrue(result['passed'])
        c = result['comparison']['gpuWithSubmitMs']
        self.assertEqual((c['renderSavedMs'], c['warpIncrementMs'], c['netSavedMs'], c['netReductionPercent']), (10, 3, 7, 28))

    def test_paired_capture_is_not_a_performance_result(self):
        r = dict(self.run, kind='direct_paired_warp_diagnostic', performanceBenchmark=False, samples=[],
                 captures=dict(completed=4, keyMask=15, busy=False, failure=''))
        result = summarize(r)
        self.assertTrue(result['passed']);self.assertEqual(result['comparison'], {})
        for mutate in (lambda x:x['captures'].update(completed=3), lambda x:x['captures'].update(keyMask=7),
                       lambda x:x['captures'].update(busy=True), lambda x:x.update(samples=self.run['samples']),
                       lambda x:x.update(performanceBenchmark=True), lambda x:x.update(phase=3)):
            wrong = copy.deepcopy(r);mutate(wrong);self.assertFalse(summarize(wrong)['passed'])

    def test_water_diagnostics_do_not_certify_timing_as_quality(self):
        self.run['warp'].update(completed=100, waterFrames=90,
            water=dict(materialFramesByEye=[50, 50], readyFramesByEye=[45, 45], invalidOpticsFrames=10))
        r = summarize(self.run)
        self.assertTrue(r['passed'])
        self.assertEqual(len(r['waterDiagnostics']['warnings']), 2)
        self.assertFalse(r['waterDiagnostics']['visualQualityValidated'])
        self.assertIsNone(r['waterDiagnostics']['sameEyeHistoryAvailableFrames'])
        self.run['warp'].update(waterSameEyeHistoryAvailableFrames=99, waterFrames=100,
            water=dict(materialFramesByEye=[50, 50], readyFramesByEye=[50, 50], invalidOpticsFrames=10))
        r = summarize(self.run)['waterDiagnostics']
        self.assertEqual(len(r['warnings']), 1)
        self.assertEqual(r['sameEyeHistoryAvailableFrames'], 99)

    def test_source_capture_never_reports_performance(self):
        r = dict(self.run, performanceBenchmark=False, samples=[],
                 sourceEvidence=dict(enabled=True, completed=24, queuedByPhase=[8, 8, 0, 0, 0, 8], busy=False, failure=''))
        result = summarize(r)
        self.assertTrue(result['passed']);self.assertEqual(result['comparison'], {})
        for mutate in (lambda x:x['sourceEvidence'].update(completed=23),
                       lambda x:x['sourceEvidence'].update(queuedByPhase=[8, 8, 0, 0, 8, 0]),
                       lambda x:x['sourceEvidence'].update(busy=True),
                       lambda x:x.update(samples=self.run['samples']), lambda x:x.update(phase=5)):
            wrong = copy.deepcopy(r);mutate(wrong);self.assertFalse(summarize(wrong)['passed'])

    def test_bad_samples_and_modes(self):
        for mutate in (
            lambda r: r.update(phase=5),
            lambda r: r.update(error='warp_failed'),
            lambda r: r['samples'][160]['counts'].update(warpCompleted=0),
            lambda r: r['samples'][160].update(reduced=False),
            lambda r: r['samples'][160].update(width=7000),
            lambda r: r['samples'][160].update(gpuWithSubmitMs=float('nan')),
            lambda r: r.update(samples=[s for s in r['samples'] if s['phase'] != 2 or s['eye'] == 0]),
        ):
            with self.subTest(mutate=mutate):
                r = copy.deepcopy(self.run)
                mutate(r)
                self.assertFalse(summarize(r)['passed'])

    def test_transition_and_old_epoch_excluded(self):
        for field, value in (('settled', False), ('valid', False), ('epoch', 0), ('error', 2)):
            s = copy.deepcopy(self.run['samples'][160])
            s.update({field: value, 'gpuWithSubmitMs': 999})
            self.run['samples'].append(s)
        self.assertEqual(summarize(self.run)['comparison']['gpuWithSubmitMs']['netSavedMs'], 7)

    def test_stage_breakdown_and_bad_markers(self):
        self.run['warpStageNames'] = ['seal', 'mask', 'world', 'player', 'ui', 'pack']
        for s in self.run['samples']:
            warped = s['phase'] in (2, 3)
            s.update(warpTimestampMask=127 if warped else 0, warpStageMs=[.1, .2, 1.5, .8, .2, .1] if warped else [0]*6)
            if warped:
                s['gpuToSubmitMs'] = 15.
        result = summarize(self.run)
        self.assertTrue(result['passed'])
        self.assertEqual(result['phases'][2]['warpStageMs']['world']['median'], 1.5)
        self.assertEqual(result['phases'][3]['warpStageSamples'], 80)
        self.assertEqual(result['comparison']['gpuWithSubmitMs']['netSavedMs'], 7)
        for mutate in (
            lambda r: r['samples'][160].update(warpTimestampMask=63),
            lambda r: r['samples'][160].update(warpStageMs=[0]*5),
            lambda r: r['samples'][160].update(warpStageMs=[1]*6),
            lambda r: r['samples'][160].update(warpStageMs=[float('nan')]*6),
            lambda r: r['samples'][160].update(warpStageMs=[-1]*6),
            lambda r: r['samples'][0].update(warpTimestampMask=127),
        ):
            with self.subTest(mutate=mutate):
                r = copy.deepcopy(self.run)
                mutate(r)
                self.assertFalse(summarize(r)['passed'])


if __name__ == '__main__':
    unittest.main()
