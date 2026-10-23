import unittest
from afw_finished_compare_report import report


def fixture():
    logs = []
    for p in range(5):
        logs.append(f'AFW FinishedCompare V117 phase={p} frames={p*512} completed={int(p==4)}')
        if p == 4:
            break
        native = p in (0, 3)
        for i in range(1, 513):
            seq = p * 512 + i
            components = (10, 0, 0, 1, 11) if native else (6, .2, 1, .8, 8)
            logs.append(f'AFW FinishedTiming V117 sample seq={seq} mode={"canvas_native" if native else "finished_afw"} '
                        f'phase={p} ordinal={i} valid=1 disjoint=0 reason=0 markers={481 if native else 511} '+
                        ' '.join(f'{k}={v}' for k, v in zip(('engineMs','boundaryCopiesMs','reconstructionMs','uploadsMs','totalMs'), components))+
                        f' reference=overscan_canvas settle={int(i<=120)}')
    inp = 'AFW FinishedPost V117 ready=1\n'
    for eye in (0, 1):
        inp += f'AFW FinishedPost V117 final eye={eye} issuedPixels=51 nativePixels=100 originalShader=1 currentSamplingMap=original restored=1\n'
    return '\n'.join(logs), inp


class ReportTests(unittest.TestCase):
    def test_settling_and_scope(self):
        r = report(*fixture())
        self.assertTrue(r['complete'], r['reasons'])
        self.assertEqual(r['rejected']['settling'], 480)
        self.assertEqual(r['phases']['1']['totalMs']['samples'], 392)
        self.assertEqual(r['comparison']['intervalSavedMs'], 3)
        self.assertFalse(r['ordinaryNativeComparison'])
        self.assertFalse(r['appGPUBusyTime'])

    def test_query_failures_excluded(self):
        b, i = fixture()
        b = b.replace('valid=1 disjoint=0 reason=0', 'valid=0 disjoint=1 reason=0', 1)
        r = report(b, i)
        self.assertTrue(r['complete'])
        self.assertEqual(r['rejected']['invalid_query'], 1)

    def test_version_requires_matching_receipts(self):
        b, i = fixture()
        self.assertFalse(report(b, i, version='V118')['complete'])
        self.assertTrue(report(b.replace('V117','V118'), i.replace('V117','V118'), version='V118')['complete'])

    def test_reject_bad_boundaries_modes_and_values(self):
        b, i = fixture()
        for old, new in [('markers=511', 'markers=481'), ('totalMs=8', 'totalMs=0'),
                         ('engineMs=6', 'engineMs=nan'), ('mode=finished_afw', 'mode=canvas_native'),
                         ('totalMs=8', 'totalMs=9'), ('settle=0', 'settle=1')]:
            with self.subTest(new=new):
                self.assertFalse(report(b.replace(old, new, 1), i)['complete'])

    def test_missing_or_duplicate_evidence(self):
        b, i = fixture()
        self.assertFalse(report(b.replace('phase=4 frames=2048 completed=1', ''), i)['complete'])
        sample = next(l for l in b.splitlines() if 'sample seq=130 ' in l)
        self.assertFalse(report(b+'\n'+sample, i)['complete'])
        self.assertFalse(report(b, i.replace('eye=1', 'eye=0'))['complete'])

    def test_menu_settle_restart(self):
        b, i = fixture()
        # A menu after ordinal 160 restarts settling without reusing sequences.
        for n in range(161, 513):
            b = b.replace(f'phase=1 ordinal={n} ', f'phase=1 ordinal={n-160} ')
            if n <= 280:
                b = b.replace(f'seq={512+n} mode=finished_afw phase=1 ordinal={n-160} valid=1 disjoint=0 reason=0 markers=511 engineMs=6 boundaryCopiesMs=0.2 reconstructionMs=1 uploadsMs=0.8 totalMs=8 reference=overscan_canvas settle=0',
                              f'seq={512+n} mode=finished_afw phase=1 ordinal={n-160} valid=1 disjoint=0 reason=0 markers=511 engineMs=6 boundaryCopiesMs=0.2 reconstructionMs=1 uploadsMs=0.8 totalMs=8 reference=overscan_canvas settle=1')
        r = report(b, i)
        self.assertTrue(r['complete'], r['reasons'])
        self.assertEqual(r['phases']['1']['totalMs']['samples'], 272)


if __name__ == '__main__':
    unittest.main()
