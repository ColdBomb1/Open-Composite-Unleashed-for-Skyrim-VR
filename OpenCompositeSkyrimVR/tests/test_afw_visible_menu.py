import copy
import unittest
from unittest.mock import patch
import afw_visible_menu as subject
import test_afw_player_reconstruction as player_fixtures
import test_afw_owned_warp as warp_fixtures


class VisibleMenuEvidence(unittest.TestCase):
    def setUp(self):
        self.rows=[('run',dict(event='header',colorSequenceFrameLimit=4))]
        self.rows += [('run',dict(event='frame_end',frame=100+i,colorFrame=True,phase=4,colorPhase=4)) for i in range(4)]
        self.result=dict(complete=True,targetUI=dict(complete=True,frames=[dict(verified=True) for _ in range(2)]+[
            dict(verified=True,sourceUIChangedPixels=400,targetUIChangedPixels=420),
            dict(verified=True,sourceUIChangedPixels=410,targetUIChangedPixels=400)]))

    def valid(self):return subject.visible_menu_evidence(self.rows,self.result)['complete']
    def test_visible_menu(self):self.assertTrue(self.valid())
    def test_closed_menu_not_accepted(self):
        self.rows[1][1]['phase']=3;self.assertFalse(self.valid())
    def test_wrong_color_phase(self):
        self.rows[1][1]['colorPhase']=3;self.assertFalse(self.valid())
    def test_incomplete_pipeline(self):
        self.result['complete']=False;self.assertFalse(self.valid())
    def test_empty_source_ui(self):
        self.result['targetUI']['frames'][2]['sourceUIChangedPixels']=0;self.assertFalse(self.valid())
    def test_empty_target_ui(self):
        self.result['targetUI']['frames'][3]['targetUIChangedPixels']=0;self.assertFalse(self.valid())

    def empty_player(self,stale=False):
        case=player_fixtures.PlayerEvidence();case.setUp();self.addCleanup(case.doCleanups)
        for _,row in case.rows:
            if row['event']=='finished_frame_player':row['draws']=0
            if row['event']!='finished_frame_player_files':continue
            for plane in row['planes']:
                if plane['plane'] not in ('source-mask','player'):continue
                import hashlib
                path=case.base/'runtime/run/player-frames'/plane['file']
                data=bytes([1 if stale else 0])*path.stat().st_size;path.write_bytes(data)
                plane['sha256']=hashlib.sha256(data).hexdigest()
        return case

    def test_menu_without_hands_clears_player_layer(self):
        case=self.empty_player()
        with patch.object(subject.suite,'BASE',case.base):
            self.assertTrue(subject.suite.player_evidence(case.rows,require_player=False)['complete'])
            self.assertFalse(subject.suite.player_evidence(case.rows)['complete'])

    def test_menu_rejects_stale_player_pixels(self):
        case=self.empty_player(stale=True)
        with patch.object(subject.suite,'BASE',case.base):
            self.assertFalse(subject.suite.player_evidence(case.rows,require_player=False)['complete'])

    def menu_rows(self):
        rows=warp_fixtures.fixture()
        for _,row in rows:
            if row.get('phase')==3:row['phase']=4
        return rows

    def test_menu_phase_keeps_all_ownership_checks(self):
        rows=self.menu_rows()
        self.assertTrue(subject.suite.owned.analyze(rows,True,phase=4)['complete'])
        self.assertFalse(subject.suite.owned.analyze(rows,True)['complete'])

    def test_wrong_phase_frame_cannot_complete_menu(self):
        rows=self.menu_rows()
        next(row for _,row in rows if row.get('event')=='frame_end')['phase']=3
        self.assertFalse(subject.suite.owned.analyze(rows,True,phase=4)['complete'])

    def test_invalid_phase(self):
        with self.assertRaises(ValueError):subject.suite.owned.analyze(self.menu_rows(),True,phase=2)


if __name__=='__main__':unittest.main()
