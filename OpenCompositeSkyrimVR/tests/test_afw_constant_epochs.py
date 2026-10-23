"""Reject unsafe derived CPU references across writes, GPU work and frames."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest

from resolve_afw_constant_epochs import resolve


class EpochTests(unittest.TestCase):
    def capture(self, records, schema=4):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root/'cpu-constants').mkdir()
            hashes = []
            for byte in (1, 2):
                data = bytes([byte])*16
                code = hashlib.sha256(data).hexdigest()
                hashes.append(code)
                (root/'cpu-constants'/(code+'.bin')).write_bytes(data)
            rows = [dict(event='header', schema=schema), dict(event='resource', id=1, bytes=16),
                    dict(event='shader', sha256='code', bindings=[dict(name='VRValues', type=0, slot=13, count=1)])]
            frames = sorted({r.get('frame', 16) for r in records})
            for frame in frames:
                rows += [dict(event='frame_begin', phase=3, frame=frame), dict(event='frame_end', phase=3, frame=frame)]
            for i, item in enumerate(records):
                order, frame = item.get('order', i+1), item.get('frame', 16)
                if 'op' in item:
                    rows.append(dict(event='resource_operation', phase=3, frame=frame, order=order,
                                     operation=item['op'], destination=1, mapType=item.get('mapType', 2)))
                    continue
                content = dict(available=False, reason='not_sampled_for_this_draw')
                if 'sample' in item:
                    content = dict(available=True, sha256=hashes[item['sample']], bytes=16, gpuReadback=False)
                added = [dict(event='state', id=i, vs=dict(sha256='code', bindings=[
                    dict(type=0, slot=13, resource=1, firstConstant=0, constantCount=4096, cpuContents=content)]),
                    outputs=[dict(resource=1)] if item.get('gpu') else []),
                    dict(event='command', phase=3, frame=frame, order=order, state=i)]
                if schema == 6:
                    binding = added[0]['vs']['bindings'][0]
                    del binding['cpuContents']
                    added[1]['constantSamples'] = [dict(stage='vs', **binding, cpuContents=content)]
                rows += added
            path = root/'execution.jsonl'
            path.write_text('\n'.join(json.dumps(row) for row in rows), encoding='utf-8')
            return resolve(path)

    def test_bidirectional_epoch(self):
        report = self.capture([{}, dict(sample=0), {}])
        self.assertEqual(report['counts']['resolvedFromUnchangedEpoch'], 2)
        self.assertEqual(len(report['references']), 2)
        self.assertTrue(all(not r['liveRewriteQualified'] for r in report['references']))

    def test_each_observed_mutation_splits_epoch(self):
        for operation in ('Map', 'Unmap', 'UpdateSubresource', 'CopyResource', 'DiscardResource',
                          'ClearView', 'ExecuteCommandList'):
            with self.subTest(operation=operation):
                report = self.capture([dict(sample=0), {}, dict(op=operation), {}, dict(sample=1)])
                self.assertEqual(report['counts']['resolvedFromUnchangedEpoch'], 2)
                self.assertNotEqual(report['references'][0]['cpuSHA256'], report['references'][1]['cpuSHA256'])

    def test_bound_gpu_output_splits_epoch(self):
        report = self.capture([dict(sample=0), dict(gpu=True), {}, dict(sample=1)])
        self.assertEqual(report['counts']['resolvedFromUnchangedEpoch'], 2)
        self.assertNotEqual(report['references'][0]['cpuSHA256'], report['references'][1]['cpuSHA256'])

    def test_no_recovery_across_frame_boundary(self):
        report = self.capture([dict(frame=16), dict(frame=17, sample=0)])
        self.assertEqual(report['counts']['unresolved'], 1)
        self.assertFalse(report['references'])

    def test_conflicting_snapshots_without_barrier_rejected(self):
        with self.assertRaisesRegex(AssertionError, 'Conflicting snapshots'):
            self.capture([dict(sample=0), dict(sample=1)])

    def test_schema6_per_command_samples_obey_write_barriers(self):
        report = self.capture([dict(sample=0), {}, dict(op='UpdateSubresource'), {}, dict(sample=1)], schema=6)
        self.assertEqual(report['counts']['resolvedFromUnchangedEpoch'], 2)
        self.assertNotEqual(report['references'][0]['cpuSHA256'], report['references'][1]['cpuSHA256'])
        with self.assertRaisesRegex(AssertionError, 'Conflicting snapshots'):
            self.capture([dict(sample=0), dict(sample=1)], schema=6)


if __name__ == '__main__':
    unittest.main()
