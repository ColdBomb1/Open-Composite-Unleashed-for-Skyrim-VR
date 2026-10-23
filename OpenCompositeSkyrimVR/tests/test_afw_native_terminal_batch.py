import copy
import unittest
from afw_native_terminal_batch import accept,PROGRAMS
from afw_native_volumetric_history import failure_report
from test_afw_native_reflection_batch import fixture as raster_fixture


def fixture():
    prior,rows,expected=raster_fixture()
    for (run,frame),e in expected.items():
        row=next(r for k,r in rows if k==run and r['frame']==frame);row['event']='native_terminal_batch_end'
        row['results']=[];row['producer']['stages']=[];e.clear()
        for name,(code,_,compute) in PROGRAMS.items():
            e[name]=dict(draws=int(not compute),dispatches=int(compute),programs={code:1},width=8,height=5,bytesPerPixel=4,target=min(PROGRAMS[name][1]))
            row['results'].append(dict(stage=name,captured=True,draws=int(not compute),referenceDraws=2*int(not compute),
                dispatches=int(compute),referenceDispatches=2*int(compute),programs={code:1},
                results=[dict(eye=i,output=0,available=True,comparison=dict(available=True,changedBytes=0)) for i in (0,1)]))
            row['producer']['stages'].append(dict(stage=name,draws=int(not compute),cameraDraws=2*int(not compute),referenceDraws=0,
                dispatches=int(compute),cameraDispatches=2*int(compute),referenceDispatches=0,exports=1,programs={code:1}))
        row['report']['readbackBytes']=960
        for owner in (row['report'],row['producer']['report']):owner.update(ownedStencilCopies=2,ownedStencilCopyBytes=320)
    return prior,rows,expected


class NativeVolumetric(unittest.TestCase):
    def case(self,change=None):
        p,r,e=fixture()
        if change:change(p,r,e)
        return accept(p,r,e)
    def test_exact(self):self.assertTrue(self.case()['complete'])
    def test_missing_frame(self):self.assertFalse(self.case(lambda p,r,e:r.pop())['complete'])
    def test_duplicate(self):self.assertFalse(self.case(lambda p,r,e:r.append(copy.deepcopy(r[0])))['complete'])
    def test_blur_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['results'][2]['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_raster_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['results'][0]['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_extra_dispatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['stages'][2].update(cameraDispatches=3))['complete'])
    def test_wrong_program(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['stages'][2].update(programs={'bad':1}))['complete'])
    def test_wrong_export(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['stages'][2].update(exports=2))['complete'])
    def test_reference_feed(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['report'].update(referenceUsedByProduction=True))['complete'])
    def test_aborted_stream(self):
        report=failure_report([('run',dict(event='command_failure',frame=12,reason='trial_ui_flush',
            depthStream=dict(firstFailure=dict(reason='volumetric_control_draw'))))],KeyError('draws'))
        self.assertFalse(report['complete'])
        self.assertEqual(report['failures'][0]['firstFailure']['reason'],'volumetric_control_draw')
    def test_collector_bug_without_abort(self):self.assertIsNone(failure_report([],KeyError('draws')))
    def test_missing_history_stage(self):
        self.assertFalse(self.case(lambda p,r,e:r[0][1]['results'].pop())['complete'])
    def test_wrong_reduction_target(self):self.assertFalse(self.case(lambda p,r,e:next(iter(e.values()))['tonemap'].update(target=114))['complete'])
    def test_missing_stencil_copy(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['report'].update(ownedStencilCopies=1))['complete'])
    def test_readback(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['report'].update(readbackBytes=959))['complete'])


if __name__=='__main__':unittest.main()
