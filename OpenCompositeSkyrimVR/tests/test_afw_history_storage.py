import copy
import unittest

from afw_history_storage import HISTORIES, history_evidence


def rows():
    result = [('run', dict(event='header', reusableProducerStorage=True))]
    for frame in range(4):
        result.append(('run', dict(event='frame_end', frame=frame, colorFrame=True)))
        for kind, leases in HISTORIES.items():
            result.append(('run', dict(event=f'{kind}_history_commit', frame=frame, success=True,
                history=dict(frame=frame, committed=True, storageLeases=leases))))
    return result


class HistoryEvidence(unittest.TestCase):
    def test_complete(self):
        report = history_evidence(rows())
        self.assertTrue(report['complete'])
        self.assertEqual(len(report['commits']), 16)
        self.assertFalse(report['continuousProducer'])
        self.assertFalse(report['performanceMeasured'])

    def test_all_history_leases_required(self):
        for kind, expected in HISTORIES.items():
            for value in (None, 0, expected + 1):
                r = rows()
                entry = next(v for _, v in r if v.get('event') == f'{kind}_history_commit')
                entry['history']['storageLeases'] = value
                self.assertFalse(history_evidence(r)['complete'], (kind, value))

    def test_commit_success_and_frame_required(self):
        for key, value in (('committed', False), ('frame', 17)):
            r = rows()
            r[-1][1]['history'][key] = value
            self.assertFalse(history_evidence(r)['complete'])
        r = rows()
        r[-1][1]['success'] = False
        self.assertFalse(history_evidence(r)['complete'])

    def test_duplicate_missing_or_extra_commits_rejected(self):
        self.assertFalse(history_evidence(rows()[:-1])['complete'])
        r = rows()
        r.append(copy.deepcopy(r[-1]))
        self.assertFalse(history_evidence(r)['complete'])
        r = rows()
        r[-1][1]['frame'] = 0
        r[-1][1]['history']['frame'] = 0
        self.assertFalse(history_evidence(r)['complete'])

    def test_runtime_must_match_finished_frame(self):
        r = rows()
        run, entry = r[-1]
        r[-1] = ('other-run', entry)
        self.assertFalse(history_evidence(r)['complete'])
        r = rows()
        r[0][1]['reusableProducerStorage'] = False
        self.assertFalse(history_evidence(r)['complete'])
        r = rows()
        r.append(('run', dict(event='frame_end', frame=0, colorFrame=True)))
        self.assertFalse(history_evidence(r)['complete'])


if __name__ == '__main__':
    unittest.main()
