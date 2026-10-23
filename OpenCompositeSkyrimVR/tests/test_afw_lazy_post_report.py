import unittest
from pathlib import Path
from afw_lazy_post_report import report

ROOT = Path(__file__).parent / 'artifacts/v123-post-budget/run-20261002-010919'


class LazyToneReportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Historical logs supply the unchanged V122 timing protocol only.
        # Synthetic V124 receipts test validation; these are not game results.
        cls.backend = (ROOT/'OCUnleashedSKSE.log').read_text(errors='replace').replace('postAudit=1', 'postAudit=0')
        cls.inp = (ROOT/'OpenCompositeInput.log').read_text(errors='replace')
        cls.ready = '\nAFW LazyPost V124 ready=1 originalTone=1 currentFinalMap=1 GPUConstantSnapshot=1 fullFallback=1\n'
        cls.frames = (
            'AFW LazyPost V124 frame seq=800 eye=0 queued=2 cropped=2 full=0 eye0=1 eye1=1 crop0=1 crop1=1 nativePixels=200 issuedPixels=110 pending=0 restored=1\n'
            'AFW LazyPost V124 frame seq=801 eye=1 queued=3 cropped=3 full=0 eye0=1 eye1=2 crop0=1 crop1=2 nativePixels=300 issuedPixels=165 pending=0 restored=1\n')

    def run_report(self, frames=None, ready=None, backend=None):
        return report(self.backend if backend is None else backend,
                      self.inp+(self.ready if ready is None else ready)+(self.frames if frames is None else frames))

    def test_valid(self):
        r = self.run_report()
        self.assertTrue(r['complete'], r['reasons'])
        self.assertAlmostEqual(r['toneOptimization']['pixelWorkReductionPercent'], 45)
        self.assertFalse(r['savingsCapEstablished'])

    def test_no_hook(self):
        self.assertFalse(self.run_report(ready='')['complete'])

    def test_formatted_booleans(self):
        r = self.run_report(self.frames.replace('pending=0', 'pending=false'),
                            self.ready.replace('ready=1', 'ready=true'))
        self.assertTrue(r['complete'], r['reasons'])

    def test_formatted_failure(self):
        self.assertFalse(self.run_report(ready=self.ready.replace('ready=1', 'ready=false'))['complete'])
        self.assertFalse(self.run_report(self.frames.replace('pending=0', 'pending=true'))['complete'])

    def test_unknown_booleans(self):
        self.assertFalse(self.run_report(ready=self.ready.replace('ready=1', 'ready=unknown'))['complete'])
        self.assertFalse(self.run_report(self.frames.replace('pending=0', 'pending=unknown'))['complete'])

    def test_actual_v124_log(self):
        run = Path(__file__).parent / 'artifacts/v124-lazy-post/run-20261002-074644'
        r = report((run/'OCUnleashedSKSE.log').read_text(errors='replace'),
                   (run/'OpenCompositeInput.log').read_text(errors='replace'))
        self.assertTrue(r['complete'], r['reasons'])
        self.assertEqual(r['toneOptimization']['last']['cropped'], 2048)
        self.assertEqual(r['toneOptimization']['last']['full'], 0)

    def test_guard_failed(self):
        self.assertFalse(self.run_report(ready=self.ready+'AFW LazyPost V124 ready=0 reason=failed\n')['complete'])

    def test_pending(self):
        self.assertFalse(self.run_report(self.frames.replace('pending=0', 'pending=1'))['complete'])

    def test_wrong_eye(self):
        self.assertFalse(self.run_report(self.frames.replace('seq=801 eye=1', 'seq=801 eye=0'))['complete'])

    def test_no_crop(self):
        self.assertFalse(self.run_report(self.frames.replace('crop0=1', 'crop0=0'))['complete'])

    def test_bad_counts(self):
        self.assertFalse(self.run_report(self.frames.replace('queued=3', 'queued=4'))['complete'])

    def test_instrumented(self):
        original = (ROOT/'OCUnleashedSKSE.log').read_text(errors='replace')
        self.assertFalse(self.run_report(backend=original)['complete'])


if __name__ == '__main__':
    unittest.main()
