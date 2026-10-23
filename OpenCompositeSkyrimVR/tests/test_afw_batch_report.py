import unittest
import re
from unittest.mock import patch
from afw_batch_report import MASKS, batch_report
from patch_afw_geometry_batch import patch_family, patch_vr


def fixture():
    lines = ['AFW Batch V1 masks=0,1,2,4,7,7,4,2,1,0 blockFrames=256 preparation=0 warp=0 baseline=V44',
             'AFW GeometryEye V1 requested=7 ready=1']
    gpu = []
    for phase in range(11):
        mask = MASKS[phase] if phase < 10 else 0
        lines.append(f'AFW Batch phase={phase} mask={mask} attempt=2 seq={phase*256} beginTickMs={1000+phase*1000} taggedVS=70 taggedPS=800')
        if phase == 10:
            break
        for j in range(20):
            value = 7.2 - .1*mask + .02*phase  # Linear drift cancels in mirrored means.
            gpu.append(f'AFW Isolation gpu beginTickMs={1200+phase*1000+j*25} renderMs={value} submitMs=0.1 totalMs={value+.1}')
            lines.append(f'AFW EngineEye appGpu serial={1+phase*100+j} beginTickMs={1200+phase*1000+j*25} gpuMs={value+.1}')
        for eye in (0, 1):
            for j in range(6):
                seq = phase*256+2*j+eye
                lines.append(f'AFW EngineEye sample phase={phase+10} eye={eye} candidate=true mono=100 confirmedMono=100')
                for family in (1, 2, 4):
                    # No water in this fixture; report this as untested.
                    eligible = 0 if family == 2 else 5
                    mono = eligible if mask & family else 0
                    lines.append(f'AFW GeometryEye sample seq={seq} eye={eye} section=batch phase={phase} attempt=2 family={family} mask={mask} candidate=true eligible={eligible} mono={mono} confirmed={mono}')
                for kind in ('Deferred', 'Burley'):
                    lines.append(f'AFW {kind}Eye sample phase={phase+10} eye={eye} trace=false attempt=2 ready=true candidate=true taggedCS=1 qualified=1 seen=1 reduced=1 rejected=0 nativeGroups=200 issuedGroups=100')
                lines.append(f'AFW ShadowEye sample phase={phase+10} eye={eye} trace=false attempt=2 ready=true candidate=true taggedCS=2 qualified=2 seen=2 skipped=1 rejected=0 syncFallback=0')
    return '\n'.join(lines), '\n'.join(gpu)


class BatchReportTests(unittest.TestCase):
    def report(self, source=None, gpu=None, primary=True):
        default_source, default_gpu = fixture()
        with patch('afw_batch_report.isolation_report', return_value={'validComparison': primary}):
            return batch_report(default_source if source is None else source, default_gpu if gpu is None else gpu)

    def test_balanced_individual_and_combined_costs(self):
        r = self.report()
        self.assertTrue(r['validComparison'], r['invalidReasons'])
        self.assertAlmostEqual(r['arms']['7']['savedVsV44Ms'], .7)
        self.assertAlmostEqual(r['arms']['1']['savedVsV44Ms'], .1)
        self.assertFalse(r['familyCoverage']['2']['exercised'])
        self.assertTrue(r['familyCoverage']['1']['exercised'])

    def test_stale_attempt_rejected(self):
        self.assertFalse(self.report(fixture()[0].replace('attempt=2 family=1', 'attempt=1 family=1'))['validComparison'])

    def test_missing_terminal_boundary_rejected(self):
        self.assertFalse(self.report(fixture()[0].rsplit('AFW Batch phase=10', 1)[0])['validComparison'])

    def test_unconfirmed_mono_rejected(self):
        self.assertFalse(self.report(fixture()[0].replace('confirmed=5', 'confirmed=0'))['validComparison'])

    def test_inactive_family_mutation_rejected(self):
        self.assertFalse(self.report(fixture()[0].replace('eligible=5 mono=0 confirmed=0', 'eligible=5 mono=5 confirmed=5'))['validComparison'])

    def test_foundation_policy_must_remain_constant(self):
        self.assertFalse(self.report(fixture()[0].replace('skipped=1', 'skipped=0'))['validComparison'])

    def test_primary_failure_is_fatal(self):
        self.assertFalse(self.report(primary=False)['validComparison'])

    def test_restart_discards_old_blocks(self):
        text, gpu = fixture()
        self.assertTrue(self.report(text+'\nAFW Batch restart attempt=2\n'+text, gpu)['validComparison'])

    def test_duplicate_or_nonfinite_timing_rejected(self):
        text, gpu = fixture()
        self.assertFalse(self.report(text, gpu+'\n'+gpu.splitlines()[0])['validComparison'])
        self.assertFalse(self.report(text, re.sub(r'renderMs=[^ ]+', 'renderMs=nan', gpu, count=1))['validComparison'])

    def test_duplicate_receipt_rejected(self):
        text, _ = fixture()
        row = next(s for s in text.splitlines() if 'AFW GeometryEye sample ' in s)
        self.assertFalse(self.report(text+'\n'+row)['validComparison'])

    def test_coarse_clock_collision_with_distinct_serials_accepted(self):
        text, gpu = fixture()
        # Identical tick AND elapsed time can still describe independent queries.
        result = self.report(text.replace('beginTickMs=1225', 'beginTickMs=1200'),
                             gpu.replace('beginTickMs=1225', 'beginTickMs=1200'))
        self.assertTrue(result['validComparison'], result['invalidReasons'])
        self.assertEqual(result['blocks']['0']['sharedBeginTicks'], 1)
        self.assertEqual(result['blocks']['0']['publishedSamples'], 20)

    def test_duplicate_serial_rejected_even_with_changed_time(self):
        text, gpu = fixture()
        self.assertFalse(self.report(text.replace('serial=2 ', 'serial=1 '), gpu)['validComparison'])

    def test_missing_published_receipt_rejected(self):
        text, gpu = fixture()
        text = '\n'.join(s for s in text.splitlines() if 'appGpu serial=1 ' not in s)
        self.assertFalse(self.report(text, gpu)['validComparison'])

    def test_source_patch_rejects_unknown_or_occupied_contract(self):
        with self.assertRaises(ValueError):
            patch_vr('unknown')
        with self.assertRaises(ValueError):
            patch_family('cbuffer grass : register(b7){}', 1)
        with self.assertRaises(ValueError):
            patch_family('uint eyeIndex = input.EyeIndex;', 1)


if __name__ == '__main__':
    unittest.main()
