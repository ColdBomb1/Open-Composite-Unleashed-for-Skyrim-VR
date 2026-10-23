import unittest
from afw_render_isolation_report import isolation_report
from test_afw_engine_eye_report import fixture

INPUT = 'AFW EngineEye measurement mode=render_isolation baseline=native_stereo preparation=0 warp=0\n'
BACKEND = 'AFW/ASW providers OFF, preparation OFF, generation OFF\n'


def backend():
    lines = [BACKEND]
    for phase in range(4):
        for s in range(20):
            # Present costs deliberately increase; render savings must not be
            # conflated with the total interval or blank-eye clearing cost.
            render, submit = (6, 2) if phase in (1, 2) else (10, 1)
            lines.append(f'AFW Isolation gpu beginTickMs={1200+phase*1000+s*25} totalMs={render+submit} renderMs={render} submitMs={submit}')
    return '\n'.join(lines)


class IsolationReportTests(unittest.TestCase):
    def test_stage_attribution_is_not_claimed_as_full_limit(self):
        r = isolation_report(INPUT+fixture(), backend())
        self.assertTrue(r['validComparison'], r['invalidReasons'])
        self.assertEqual(r['comparison']['renderMs']['saved'], 4)
        self.assertEqual(r['comparison']['submitMs']['saved'], -1)
        self.assertEqual(r['comparison']['totalMs']['saved'], 3)
        self.assertFalse(r['theoreticalLimitEstablished'])
    def test_missing_render_marker_rejected(self):
        self.assertFalse(isolation_report(INPUT+fixture(), backend().replace('renderMs=6', 'renderMs=0'))['validComparison'])
    def test_reconstruction_contamination_rejected(self):
        self.assertFalse(isolation_report(INPUT+fixture(), backend()+'\nAFW: submitted current eye 1')['validComparison'])
    def test_ordinary_afw_cannot_become_native_baseline(self):
        self.assertFalse(isolation_report(fixture(), backend())['validComparison'])
    def test_unconfirmed_draws_remain_rejected(self):
        self.assertFalse(isolation_report(INPUT+fixture().replace('confirmedMono=10', 'confirmedMono=0'), backend())['validComparison'])


if __name__ == '__main__':
    unittest.main()
