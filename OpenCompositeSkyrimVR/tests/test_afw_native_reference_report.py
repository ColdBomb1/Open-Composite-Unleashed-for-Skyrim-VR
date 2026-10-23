import copy
import unittest
from afw_native_reference_report import report, compare


def logs():
    lines = [f'AFW NativeCompare V119 phase={p} frames={p*512} mode=ordinary_native block=512 settle=120 reference=ordinary_native completed={int(p==2)}' for p in range(3)]
    for eye in (0, 1):
        lines.append(f'AFW NativeOutput V119 eye={eye} source=80x80 output=80x80 crop=0,0,80,80 fov=-1,1,1,-1 originalStereo=1 canvas=0 skip=0 reducedDraws=0 postprocess=original')
    for phase in (0, 1):
        for ordinal in range(1, 513):
            lines.append(f'AFW NativeTiming V119 sample seq={phase*512+ordinal} mode=ordinary_native phase={phase} ordinal={ordinal} valid=1 disjoint=0 markers=481 reason=0 engineMs=10 boundaryCopiesMs=0 reconstructionMs=0 uploadsMs=0.1 totalMs=10.1 reference=ordinary_native settle={int(ordinal<=120)}')
    return '\n'.join(lines), 'AFW FinishedScene V118 native_owner thread=1 seq=1 reductionGranted=0'


def canvas():
    data = dict(complete=True, driftWarning=False, reference='native_stereo_on_AFW_overscan_canvas',
                boundary='native_player_view_entry_to_second_XR_image_queued',
                modes={'canvas_native': {'totalMs': {'median': 14}}, 'finished_afw': {'totalMs': {'median': 11}}})
    log = '\n'.join(f'AFW Canvas V96: eye={eye} source=100x100 crop=10,10,80,80 fov=-1.25,1.25,1.25,-1.25\nAFW Canvas V96 R3: submitted eye={eye} actual=100x100 recommended=100x100 crop=10,10,80,80 projectionUnchanged=1' for eye in (0, 1))
    return data, log


class NativeReferenceTests(unittest.TestCase):
    def test_complete_and_sequential_scope(self):
        r = report(*logs()); self.assertTrue(r['complete'], r['reasons'])
        self.assertEqual(r['metrics']['totalMs']['samples'], 784)
        c = compare(r, *canvas()); self.assertTrue(c['complete'], c['reasons'])
        self.assertAlmostEqual(c['comparison']['canvasOverheadMs'], 3.9)
        self.assertAlmostEqual(c['comparison']['finishedAFWSavedMs'], -.9)
        self.assertTrue(c['sequentialRuns'] and c['fovWithinOnePixelCropRounding'])
        self.assertFalse(c['appGPUBusyTime'] or c['acceptedV93Comparison'])

    def test_incomplete_owner_or_policy(self):
        b, i = logs()
        for backend, input_log in ((b.replace('phase=2 frames=1024', 'phase=2 frames=1023'), i), (b, ''),
                                   (b, i+'\nAFW FinishedPipeline V113 frame_begin seq=1 eye=0'),
                                   (b+'\nAFW NativeCompare V119 STOPPED reason=grid_changed', i)):
            self.assertFalse(report(backend, input_log)['complete'])

    def test_wrong_query_and_identity(self):
        b, i = logs()
        for changed in (b.replace('markers=481', 'markers=511'), b.replace('mode=ordinary_native phase=1', 'mode=finished_afw phase=1'),
                        b.replace('totalMs=10.1', 'totalMs=nan'), b.replace('ordinal=121', 'ordinal=120'), b.replace('seq=512 ', 'seq=511 ')):
            self.assertFalse(report(changed, i)['complete'])

    def test_native_grid_and_crop(self):
        b, i = logs()
        self.assertFalse(report(b.replace('output=80x80', 'output=79x80'), i)['complete'])
        self.assertFalse(report(b.replace('crop=0,0,80,80', 'crop=1,0,80,80'), i)['complete'])
        self.assertFalse(report(b.replace('fov=-1,1,1,-1', 'fov=-1,nan,1,-1'), i)['complete'])
        self.assertFalse(report(b.replace('skip=0', 'skip=1'), i)['complete'])
        self.assertFalse(report(b.replace('reducedDraws=0', 'reducedDraws=1'), i)['complete'])

    def test_reference_matching(self):
        r = report(*logs()); c, l = canvas()
        for changed in (l.replace('crop=10,10,80,80', 'crop=10,10,79,80'), l.replace('fov=-1.25,1.25,1.25,-1.25', 'fov=-2,2,2,-2'),
                        l.replace('actual=100x100', 'actual=120x100'), l.replace('AFW Canvas V96: eye=1', 'Unknown: eye=1')):
            self.assertFalse(compare(r, c, changed)['complete'])
        bad = copy.deepcopy(c); bad['complete'] = False
        self.assertFalse(compare(r, bad, l)['complete'])
        bad = copy.deepcopy(r); bad['driftWarning'] = True
        self.assertFalse(compare(bad, c, l)['complete'])

    def test_query_dropout_and_menu_settling(self):
        b, i = logs()
        # Backpressure drops queries without causing duplicate or extra rows.
        lines = [line for line in b.splitlines() if 'ordinal=200 ' not in line]
        r = report('\n'.join(lines), i); self.assertTrue(r['complete'])
        self.assertEqual(r['metrics']['totalMs']['samples'], 782)
        # A fresh ordinal after menu is a settling sample, even late in a block.
        b = b.replace('ordinal=300 ', 'ordinal=1 ')
        self.assertFalse(report(b, i)['complete'])  # mismatched settle receipt


if __name__ == '__main__':
    unittest.main()
