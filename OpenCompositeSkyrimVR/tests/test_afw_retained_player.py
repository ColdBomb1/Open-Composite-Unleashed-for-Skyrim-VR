import copy
import hashlib
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch

import afw_retained_player as subject


class GeometryEvidence(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.rows = []
        for index in range(4):
            frame, eye = 100 + index, index % 2
            common = dict(frame=frame, eye=eye, generation=10+index, width=64, height=64)
            row = dict(common, event='finished_player_geometry', source='selected_private_material_draw',
                       nativePartnerInputs=0, additionalMaterialDraws=0, stride=32, vertices=3,
                       draws=[dict(first=0, count=3, eye=eye)], filesPending=index>=2)
            self.rows += [('run', row), ('run', dict(common, event='finished_frame_output')),
                          ('run', dict(event='frame_end', frame=frame, colorFrame=True))]
            if index >= 2:
                folder = self.base/'runtime/run/player-geometry'; folder.mkdir(parents=True, exist_ok=True)
                file = folder/f'{frame}-positions.bin'
                file.write_bytes(struct.pack('<24f', *([0.,1.,2.,1.,3.,4.,5.,1.]*3)))
                self.rows.append(('run', dict(row, event='finished_player_geometry_files', file=file.name,
                    bytes=96, sha256=hashlib.sha256(file.read_bytes()).hexdigest(), afterCaptureFrame=103)))

    def result(self, rows=None):
        with patch.object(subject, 'BASE', self.base):
            return subject.geometry_evidence(self.rows if rows is None else rows)['complete']

    def test_valid_private_geometry(self):
        self.assertTrue(self.result())

    def test_requires_player_draws(self):
        self.rows[0][1]['draws'] = []; self.rows[0][1]['vertices'] = 0
        self.assertFalse(self.result())

    def test_rejects_foreign_source_generation(self):
        self.rows[1][1]['generation'] += 1
        self.assertFalse(self.result())

    def test_rejects_second_material_render(self):
        self.rows[0][1]['additionalMaterialDraws'] = 1
        self.assertFalse(self.result())

    def test_requires_contiguous_ranges(self):
        self.rows[0][1]['draws'][0]['first'] = 1
        self.assertFalse(self.result())

    def test_requires_both_saved_frames(self):
        self.assertFalse(self.result(self.rows[:-1]))

    def test_rejects_mutated_saved_data(self):
        path = next((self.base/'runtime/run/player-geometry').glob('*.bin'))
        path.write_bytes(b'\x00'*96)
        self.assertFalse(self.result())

    def test_rejects_nonfinite_even_with_matching_hash(self):
        row = next(r for _,r in self.rows if r['event']=='finished_player_geometry_files')
        path = self.base/'runtime/run/player-geometry'/row['file']
        data = bytearray(path.read_bytes()); struct.pack_into('<f',data,0,float('nan')); path.write_bytes(data)
        row['sha256'] = hashlib.sha256(data).hexdigest()
        self.assertFalse(self.result())


if __name__=='__main__':
    unittest.main()
