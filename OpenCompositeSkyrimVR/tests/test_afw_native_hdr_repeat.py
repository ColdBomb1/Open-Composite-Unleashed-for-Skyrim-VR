import copy
import unittest
from afw_native_hdr_repeat import accept_hdr, accept_terminal, STATE_CHECKS
from test_afw_native_hdr_batch import fixture as hdr_fixture
from test_afw_native_terminal_repeat import fixture as terminal_fixture


def fixture():
    p,rows,expected=hdr_fixture()
    for (run,frame),e in expected.items():
        r=next(r for k,r in rows if k==run and r['frame']==frame)
        stages=[];total=0
        for i,(name,stage) in enumerate(e.items()):
            stage['repeatInputs']=[dict(width=8,height=5,format=26,eye=0)]
            need=8*4*5*4+2*8*5*4;total+=need
            states={n:dict(available=True,identical=True,differences=[]) for n in STATE_CHECKS}
            states.update(initial=dict(available=True),validated=dict(available=True))
            report=dict(failure='',diagnostic=True,nativeColorSeeds=0,referenceUsedByProduction=False,ownedStencilCopies=0,
                depthCopies=0,readbackBytes=need,readbackBudget=1024**3,allocatedBytes=100,memoryBudget=1536*1024**2)
            inputs=dict(available=True,stage=name,results=[dict(width=8,height=5,format=26,eye=0,revision=1,earlierRevision=1,
                available=True,comparison=dict(available=True,changedBytes=0))])
            stages.append(dict(stage=name,states=states,inputs=inputs,report=report,
                earlierReference=copy.deepcopy(r['results'][i]['results']),results=[copy.deepcopy(r['results'][i])]))
        r['repeat']=dict(stages=stages,failed=False,unfinished=False,readbackBytes=total,readbackBudget=2*1024**3,referenceUsedByProduction=False)
    return p,rows,expected


class HDRRepeat(unittest.TestCase):
    def case(self,change=None,iterator=False):
        p,r,e=fixture()
        if change:change(p,r,e)
        return accept_hdr(p,iter(r) if iterator else r,e)
    def test_exact(self):self.assertTrue(self.case()['complete'])
    def test_one_shot_iterator(self):self.assertTrue(self.case(iterator=True)['complete'])
    def test_terminal_one_shot_iterator(self):
        p,r,e=terminal_fixture();self.assertTrue(accept_terminal(p,iter(r),e)['complete'])
    def test_baseline_mismatch_not_waived(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['results'][0]['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_repeat_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['stages'][6]['results'][0]['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_input_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['stages'][6]['inputs']['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_state_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['stages'][6]['states']['afterValidation'].update(identical=False,differences=['psConstants']))['complete'])
    def test_missing_stage(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['stages'].pop())['coverage'])
    def test_duplicate_event(self):self.assertFalse(self.case(lambda p,r,e:r.append(copy.deepcopy(r[0])))['coverage'])
    def test_missing_frame(self):self.assertFalse(self.case(lambda p,r,e:r.pop())['coverage'])
    def test_wrong_total_budget(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat'].update(readbackBudget=4*1024**3))['coverage'])
    def test_reference_feed(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat'].update(referenceUsedByProduction=True))['coverage'])
    def test_wrong_extent(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['stages'][0]['inputs']['results'][0].update(width=4))['coverage'])
    def test_wrong_draws(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['stages'][1]['results'][0].update(referenceDraws=4))['coverage'])
    def test_unfinished(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat'].update(unfinished=True))['coverage'])


if __name__=='__main__':unittest.main()
