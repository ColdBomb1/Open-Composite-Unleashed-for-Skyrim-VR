import copy
import unittest
from afw_native_terminal_repeat import accept, STATE_CHECKS
from test_afw_native_terminal_batch import fixture as terminal_fixture


def fixture():
    prior,rows,expected=terminal_fixture()
    descriptors=[dict(width=8,height=5,format=26,eye=0),dict(width=2,height=1,format=26,eye=0),dict(width=2,height=2,format=26,eye=0)]
    for (run,frame),e in expected.items():
        e['tonemap']['repeatInputs']=copy.deepcopy(descriptors)
        row=next(r for k,r in rows if k==run and r['frame']==frame)
        states={k:dict(available=True,identical=True,differences=[]) for k in STATE_CHECKS}
        states.update(initial=dict(available=True,state={}),validated=dict(available=True,state={}))
        inputs=[dict(**d,source=i,revision=3,earlierRevision=3,available=True,comparison=dict(available=True,changedBytes=0)) for i,d in enumerate(descriptors)]
        report=copy.deepcopy(row['report']);report.update(ownedStencilCopies=1,ownedStencilCopyBytes=160,readbackBytes=400)
        row['repeat']=dict(states=states,inputs=dict(available=True,stage='tonemap',results=inputs),
            earlierReference=copy.deepcopy(row['results'][0]['results']),results=[copy.deepcopy(row['results'][0])],report=report)
    return prior,rows,expected


class Repeat(unittest.TestCase):
    def case(self,change=None):
        p,r,e=fixture()
        if change:change(p,r,e)
        return accept(p,r,e)
    def test_exact(self):self.assertTrue(self.case()['complete'])
    def test_original_mismatch_not_waived(self):
        out=self.case(lambda p,r,e:r[0][1]['results'][0]['results'][1]['comparison'].update(changedBytes=1))
        self.assertFalse(out['complete']);self.assertTrue(out['repeatExact'])
    def test_repeat_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['results'][0]['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_original_repeat_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['earlierReference'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_input_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['inputs']['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_state_mutation(self):
        out=self.case(lambda p,r,e:r[0][1]['repeat']['states']['afterValidation'].update(identical=False,differences=['psConstants']))
        self.assertFalse(out['complete']);self.assertTrue(out['coverage'])
    def test_missing_repeat(self):self.assertFalse(self.case(lambda p,r,e:r[0][1].pop('repeat'))['coverage'])
    def test_missing_input(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['inputs']['results'].pop())['coverage'])
    def test_unavailable_state(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['states']['initial'].update(available=False))['coverage'])
    def test_changed_input_extent(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['inputs']['results'][0].update(width=4))['coverage'])
    def test_duplicate_event(self):self.assertFalse(self.case(lambda p,r,e:r.append(copy.deepcopy(r[0])))['coverage'])
    def test_missing_stencil(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['report'].update(ownedStencilCopies=0))['coverage'])
    def test_production_reference_feed(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['repeat']['report'].update(referenceUsedByProduction=True))['coverage'])


if __name__=='__main__':unittest.main()
