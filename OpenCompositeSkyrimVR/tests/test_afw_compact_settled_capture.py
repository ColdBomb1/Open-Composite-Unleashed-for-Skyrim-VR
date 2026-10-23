import unittest

from afw_compact_settled_capture import analyze_trigger, TRIGGER


def complete():
    return [dict(event='header',captureTrigger=TRIGGER),
            dict(event='capture_trigger',state=1,phase=3,frame=100),
            dict(event='capture_trigger',state=2,phase=4,frame=200),
            dict(event='visible_capture_ready',phase=4,frame=201),
            dict(event='frame_begin',phase=4,frame=216),dict(event='frame_begin',phase=4,frame=217),
            dict(event='capture_trigger',state=3,phase=3,frame=300),
            dict(event='visible_capture_ready',phase=3,frame=301),
            dict(event='frame_begin',phase=3,frame=316),dict(event='frame_begin',phase=3,frame=317),
            dict(event='summary',reason='complete',failed=False)]


class AdmissionAudit(unittest.TestCase):
    def test_deliberate_cycle(self):
        self.assertTrue(analyze_trigger(complete())['passed'])

    def test_early_world_capture_or_probe_rejected(self):
        for event in ('frame_begin','visible_capture_ready'):
            rows=complete();rows.insert(2,dict(event=event,phase=3,frame=116))
            with self.assertRaisesRegex(AssertionError,'before deliberate trigger'):
                analyze_trigger(rows)

    def test_menu_without_world_rejected(self):
        rows=complete();del rows[1]
        with self.assertRaisesRegex(AssertionError,'invalid trigger transition'):
            analyze_trigger(rows)

    def test_reload_discards_approval(self):
        rows=complete();rows.insert(7,dict(event='capture_trigger',state=0,phase=2,frame=300))
        with self.assertRaisesRegex(AssertionError,'before deliberate trigger'):
            analyze_trigger(rows)

    def test_incomplete_not_passed(self):
        rows=complete();del rows[9]
        self.assertFalse(analyze_trigger(rows)['passed'])

    def test_wrong_header_or_failed_summary(self):
        rows=complete();rows[0]['captureTrigger']='automatic'
        with self.assertRaisesRegex(AssertionError,'missing explicit trigger'):
            analyze_trigger(rows)
        rows=complete();rows[-1]['failed']=True
        self.assertFalse(analyze_trigger(rows)['passed'])


if __name__=='__main__':
    unittest.main()
