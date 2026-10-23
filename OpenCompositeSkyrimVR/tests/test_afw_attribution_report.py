import unittest
from afw_attribution_report import attribution_report, STAGES
from test_afw_engine_eye_report import fixture
from test_afw_render_isolation_report import INPUT, BACKEND, backend


def logs():
    source = [INPUT+fixture(), 'AFW Attribution hooks ready=true']
    gpu = [backend()]
    for phase in range(5):
        candidate = phase in (1, 2)
        source.append(f'AFW Attribution phase={phase} candidate={str(candidate).lower()} attempt=1 seq={10000+phase*100} beginTickMs={10000+phase*1000} separate_from_benchmark=1')
        if phase == 4:
            break
        for index in range(8):
            seq = 10000+phase*100+index
            count = 10 if candidate else 0
            source.append(f'AFW Attribution draws seq={seq} eye={index%2} phase={phase} attempt=1 eligible=10 mono={count} confirmedMono={count}')
            gpu.append(f'AFW Attribution frame seq={seq} eye={index%2} phase={phase} attempt=1 valid=1 markers=100 renderMs=10 beginTickMs={10000+phase*1000}')
            for stage in STAGES:
                gpu.append(f'AFW Attribution stage seq={seq} attempt=1 stage={stage} gpuMs=1')
    return '\n'.join(source), '\n'.join(gpu)


class AttributionTests(unittest.TestCase):
    def test_valid_partition_and_separate_benchmark(self):
        r = attribution_report(*logs())
        self.assertTrue(r['validAttribution'], r['invalidReasons'])
        self.assertEqual(r['diagnosticScopes']['renderMs']['singleEyeDiagnosticMs'], 10)
        self.assertFalse(r['theoreticalLimitEstablished'])
    def test_missing_stage(self):
        a, b = logs()
        self.assertFalse(attribution_report(a, b.replace('stage=fog', 'stage=unknown'))['validAttribution'])
    def test_unbalanced_or_overflowed_trace(self):
        a, b = logs()
        self.assertFalse(attribution_report(a, b.replace('valid=1', 'valid=0', 1))['validAttribution'])
    def test_double_counted_time(self):
        a, b = logs()
        self.assertFalse(attribution_report(a, b.replace('gpuMs=1', 'gpuMs=2', 1))['validAttribution'])
    def test_wrong_eye_receipt(self):
        a, b = logs()
        self.assertFalse(attribution_report(a.replace('draws seq=10000 eye=0', 'draws seq=10000 eye=1'), b)['validAttribution'])
    def test_wrong_candidate_receipt(self):
        a, b = logs()
        self.assertFalse(attribution_report(a.replace('confirmedMono=10', 'confirmedMono=0'), b)['validAttribution'])
    def test_restart_excludes_old_attempt(self):
        a, b = logs()
        a = a.replace('AFW Attribution phase=0', 'AFW Attribution restart attempt=1 reason=discovery\nAFW Attribution phase=0', 1)
        b += '\nAFW Attribution frame seq=1 eye=0 phase=0 attempt=0 valid=0 markers=0 renderMs=0'
        self.assertTrue(attribution_report(a, b)['validAttribution'])
    def test_v2_missing_callbacks_cannot_look_free(self):
        a, b = logs()
        a = 'AFW Attribution V2: independent subscribers\n'+a
        self.assertFalse(attribution_report(a, b)['validAttribution'])
    def test_paused_observer_rejected(self):
        a, b = logs()
        self.assertFalse(attribution_report(a+'\nAFW Attribution observer lost', b)['validAttribution'])
    def test_v2_unobserved_stage_is_unknown(self):
        a, b = logs()
        a = 'AFW Attribution V2: independent subscribers\n'+a
        b = b.replace('gpuMs=1', 'gpuMs=1 calls=1').replace('renderMs=10', 'renderMs=11')
        for phase in range(4):
            for i in range(8):
                seq=10000+phase*100+i
                b+=f'\nAFW Attribution stage seq={seq} attempt=1 stage=after_world gpuMs=1 calls=0'
        b=b.replace('stage=tonemap gpuMs=1 calls=1', 'stage=tonemap gpuMs=0 calls=0').replace('renderMs=11', 'renderMs=10')
        r=attribution_report(a,b)
        self.assertTrue(r['validAttribution'],r['invalidReasons'])
        self.assertIsNone(r['diagnosticScopes']['tonemap']['singleEyeDiagnosticMs'])
    def test_incomplete_window(self):
        a, b = logs()
        self.assertFalse(attribution_report(a.replace('AFW Attribution phase=4', 'absent phase=4'), b)['validAttribution'])
    def test_overlapping_benchmark(self):
        a, b = logs()
        self.assertFalse(attribution_report(a.replace('beginTickMs=10000', 'beginTickMs=1'), b)['validAttribution'])


if __name__ == '__main__':
    unittest.main()
