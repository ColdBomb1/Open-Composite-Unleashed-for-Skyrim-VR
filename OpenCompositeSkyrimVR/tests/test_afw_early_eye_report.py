import unittest
from unittest.mock import patch
from afw_early_eye_report import early_report


def lifecycle(token, seq, phase, attempt=0):
    eye = seq & 1
    common = f'token={token} entrySeq={seq-1} eye={eye} phase={phase} attempt={attempt} valid=true'
    return [
        f'AFW EarlyEye reserve {common} seq={seq} advances=0',
        f'AFW EarlyEye depth {common} seq={seq-1} currentEye={1-eye} advances=0',
        f'AFW EarlyEye world {common} seq={seq} advances=1',
        f'AFW EarlyEye release {common} seq={seq} advances=1 released=true worlds=1 depths=1',
        f'AFW EarlyDepth sample token={token} draws=5 rows=1 overflow=0 suppression=0',
        f'AFW EarlyDepth row token={token} row=0 technique=65537 flags=0 utility=1 main=1 colors=0 resource=123 width=5156 height=2578 array=1 samples=1 format=40 view=3 depth=1 write=1 comparison=2 stencil=0 gs=0 vsBound=1 psBound=1 vs=321 ps=432 vsBytes=100 psBytes=200 kind=2 indexed=0 instanced=5 other=0',
    ]


def logs():
    lines = ['AFW EarlyEye V1 ready=true', 'AFW EarlyDepth hooks ready=true']
    for phase in range(4):
        for i in range(6):
            seq = 100+phase*100+i
            lines += lifecycle(seq+500, seq, phase)
            lines.append(f'AFW Attribution frame token={seq+500} seq={seq} eye={seq&1} phase={phase} attempt=0 valid=1')
    return '\n'.join(lines)


class EarlyEyeReportTests(unittest.TestCase):
    def report(self, source=None, valid=True):
        with patch('afw_early_eye_report.frame_report', return_value={'validFrameProfile': valid, 'attempt': '0'}):
            return early_report(logs() if source is None else source, '')

    def test_complete_join(self):
        r = self.report()
        self.assertTrue(r['validEarlyEye'], r['invalidReasons'])
        self.assertEqual(r['joinedSamples']['0/0'], 3)
        self.assertEqual(r['depthPatterns'][0]['draws'], 120)
        self.assertFalse(r['depthSuppressionEnabled'])

    def test_invalid_frame_profile(self):
        self.assertFalse(self.report(valid=False)['validEarlyEye'])

    def test_stale_wrong_eye_or_multiple_advances(self):
        for old, new in [('valid=true', 'valid=false'), ('entrySeq=99', 'entrySeq=98'),
                         ('eye=0', 'eye=2'), ('advances=0', 'advances=1'),
                         ('seq=100 advances=1', 'seq=101 advances=1'),
                         ('currentEye=1', 'currentEye=0'), ('released=true', 'released=false'),
                         ('worlds=1', 'worlds=2'), ('depths=1', 'depths=0')]:
            with self.subTest(new=new):
                self.assertFalse(self.report(logs().replace(old, new, 1))['validEarlyEye'])

    def test_dropped_duplicate_reordered_lifecycle(self):
        lines = logs().splitlines()
        for prefix in ('AFW EarlyEye reserve ', 'AFW EarlyEye depth ', 'AFW EarlyEye world ', 'AFW EarlyEye release ', 'AFW EarlyDepth sample ', 'AFW EarlyDepth row '):
            i = next(i for i, line in enumerate(lines) if prefix in line)
            for replacement in ([], [lines[i], lines[i]]):
                self.assertFalse(self.report('\n'.join(lines[:i]+replacement+lines[i+1:]))['validEarlyEye'])
        lines[3], lines[4] = lines[4], lines[3]
        self.assertFalse(self.report('\n'.join(lines))['validEarlyEye'])

    def test_bad_depth_partition_and_metadata(self):
        for old, new in [('overflow=0', 'overflow=1'), ('suppression=0', 'suppression=1'),
                         ('draws=5', 'draws=6'), ('rows=1', 'rows=0'), ('row=0', 'row=1'),
                         ('width=5156', 'width=-1'), ('width=5156', ''), ('kind=2', 'kind=6'),
                         ('instanced=5', 'instanced=0'), ('indexed=0', 'indexed=1')]:
            with self.subTest(new=new):
                r = self.report(logs().replace(old, new, 1))
                self.assertFalse(r['validEarlyEye'])
                self.assertEqual(r['depthPatterns'], [])

    def test_missing_gpu_lifecycle_and_orphan_rows(self):
        source = logs()+'\nAFW Attribution frame token=999 seq=500 eye=0 phase=0 attempt=0 valid=1'
        self.assertFalse(self.report(source)['validEarlyEye'])
        self.assertFalse(self.report(logs().replace('row token=600', 'row token=999', 1))['validEarlyEye'])

    def test_new_frame_already_began_by_depth_is_allowed(self):
        source = logs().replace('seq=99 currentEye=1 advances=0', 'seq=100 currentEye=0 advances=1', 1)
        self.assertTrue(self.report(source)['validEarlyEye'])

    def test_old_attempt_excluded(self):
        source = 'AFW EarlyEye reserve token=1 valid=false\nAFW Attribution restart attempt=0\n'+logs()
        self.assertTrue(self.report(source)['validEarlyEye'])


if __name__ == '__main__':
    unittest.main()
