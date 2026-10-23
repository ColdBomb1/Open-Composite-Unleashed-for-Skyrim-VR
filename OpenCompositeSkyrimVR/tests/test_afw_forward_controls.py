import copy
import unittest

from afw_forward_controls import accept_controls, accept_menu
from test_afw_forward_materials import fixture
import test_afw_menu_ui as menu_fixtures


def controls():
    a,e,rows=fixture()
    for value in e.values():value.update(hdrBytes=400,hdrFormat=26)
    for _,r in rows:
        if r['event']!='native_forward_materials_end':continue
        r.update(matchedStartingColors=True,auditReadbackBytes=4400,auditReadbackTotal=4400*r['frame'],
            initialHDRResults=[dict(eye=i,comparison=dict(available=True,changedBytes=20)) for i in (0,1)],
            matchedHDRResults=[dict(eye=i,drawsAtCapture=9,comparison=dict(available=True,changedBytes=0)) for i in (0,1)])
        r['owner'].update(matchedAuditDraws=9,auditNativeDepthCopies=1)
        for x in r['results']:
            if x['target']==1:x['comparison']['changedBytes']=30
    return a,e,rows


class ForwardControlAcceptance(unittest.TestCase):
    def accept(self,mutation=None,pipeline=True):
        a,e,r=controls()
        if mutation:mutation(a,e,r)
        return accept_controls(a,pipeline,r,e)

    def test_control_and_actual_remain_distinct(self):
        r=self.accept();self.assertTrue(r['complete'])
        self.assertFalse(any(f['nativeHDRExact'] for f in r['frames']))
        self.assertFalse(r['wholePipelineReady']);self.assertFalse(r['performanceMeasured'])

    def test_matched_color_error_rejected(self):
        self.assertFalse(self.accept(lambda a,e,r:r[0][1]['matchedHDRResults'][0]['comparison'].update(changedBytes=1))['complete'])

    def test_missing_initial_input_rejected(self):
        self.assertFalse(self.accept(lambda a,e,r:r[0][1]['initialHDRResults'].pop())['complete'])

    def test_budget_rejected(self):
        self.assertFalse(self.accept(lambda a,e,r:r[0][1].update(auditReadbackBytes=2800))['complete'])

    def test_missing_replayed_draw_rejected(self):
        self.assertFalse(self.accept(lambda a,e,r:r[0][1]['owner'].update(matchedAuditDraws=8))['complete'])

    def test_native_seed_rejected(self):
        self.assertFalse(self.accept(lambda a,e,r:r[0][1]['owner'].update(nativeColorSeeds=1))['complete'])

    def test_missing_pipeline_rejected(self):self.assertFalse(self.accept(pipeline=False)['complete'])

    def menu(self,mutation=None):
        f=menu_fixtures.MenuAcceptance();f.setUp()
        for _,r in f.events:
            if r['event']=='depth_stream_end':r['report'].update(auxiliaryColorCount=5,auxiliaryColorTargets=[4,5,14,18,85])
        if mutation:mutation(f)
        return accept_menu(f.expected,f.events,True,True)['complete']

    def test_five_identified_owners(self):self.assertTrue(self.menu())

    def test_old_count_rejected(self):
        self.assertFalse(self.menu(lambda f:f.row('depth_stream_end')['report'].update(auxiliaryColorCount=4)))

    def test_wrong_owner_rejected(self):
        self.assertFalse(self.menu(lambda f:f.row('depth_stream_end')['report'].update(auxiliaryColorTargets=[4,5,14,18,84])))

    def test_ui_pixels_still_exact(self):
        self.assertFalse(self.menu(lambda f:f.row('owned_ui_end')['results'][0]['comparison'].update(changedBytes=1)))

    def test_duplicate_menu_rejected(self):
        self.assertFalse(self.menu(lambda f:f.events.append(('run',copy.deepcopy(f.row('owned_ui_end'))))))


if __name__=='__main__':unittest.main()
