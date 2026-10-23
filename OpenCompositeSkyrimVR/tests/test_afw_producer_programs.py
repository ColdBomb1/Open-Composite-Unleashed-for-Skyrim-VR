import unittest
from afw_producer_programs import program_evidence


def rows():
    out = [('run', dict(event='header', reusableProducerPrograms=True))]
    for frame in range(4):
        out += [('run', dict(event='frame_end', frame=frame, colorFrame=True)),
            ('run', dict(event='depth_stream_end', frame=frame, report=dict(producerPrograms=dict(
                enabled=True, preparations=17, hits=100+frame*100, retainedReuses=17*frame,
                epochs=17*(frame+1), evictions=0, entries=17, continuousProducer=False, performanceMeasured=False))))]
    return out


class ProducerPrograms(unittest.TestCase):
    def test_complete(self):
        self.assertTrue(program_evidence(rows())['complete'])

    def test_reject_missing_or_duplicate_frames(self):
        self.assertFalse(program_evidence(rows()[:-2])['complete'])
        r = rows()
        r[-1][1]['frame'] = 0
        self.assertFalse(program_evidence(r)['complete'])

    def test_reject_no_retained_reuse(self):
        r = rows()
        for _, v in r:
            if 'report' in v:
                v['report']['producerPrograms'].update(retainedReuses=0, epochs=17)
        self.assertFalse(program_evidence(r)['complete'])

    def test_reject_unbounded_invalid_or_uncertified_counts(self):
        for key, value in [('enabled', False), ('entries', 129), ('epochs', 200), ('evictions', 1),
            ('preparations', -1), ('hits', None), ('continuousProducer', True), ('performanceMeasured', True)]:
            r = rows()
            r[-1][1]['report']['producerPrograms'][key] = value
            self.assertFalse(program_evidence(r)['complete'], key)


if __name__ == '__main__':
    unittest.main()
