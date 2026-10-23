import unittest
import afw_same_frame_completion as subject


class SameFrameCompletion(unittest.TestCase):
    def setUp(self):
        self.rows=[];self.execution=[]
        for frame in range(100,104):
            self.rows += [('run',dict(event='frame_end',frame=frame,colorFrame=True,completionBoundary='final_ui_return')),
                ('run',dict(event='finished_boundary_tail',frame=frame,complete=True,writes=0,commands=5,operations=3))]
            self.execution.append(dict(event='finished_boundary',frame=frame,before=False,sameNativeFrame=True,stage='ISCopyDynamicFetchDisabled',phase=3,
                queryState=dict(tracked=True,entriesKnown=True,activeQueries=0,failed=False,uncertain=False),predicated=False))
    def valid(self):return subject.completion_evidence(self.rows,self.execution)['complete']
    def test_same_frame(self):self.assertTrue(self.valid())
    def test_late_completion(self):self.rows[0][1]['completionBoundary']='next_native_frame';self.assertFalse(self.valid())
    def test_late_write(self):self.rows[1][1]['writes']=1;self.assertFalse(self.valid())
    def test_unclosed_tail(self):self.rows[1][1]['complete']=False;self.assertFalse(self.valid())
    def test_missing_callback(self):self.execution.pop();self.assertFalse(self.valid())
    def test_wrong_frame(self):self.execution[0]['frame']=99;self.assertFalse(self.valid())
    def test_entry_callback(self):self.execution[0]['before']=True;self.assertFalse(self.valid())
    def test_wrong_copy(self):self.execution[0]['stage']='ISCopy';self.assertFalse(self.valid())
    def test_active_query(self):self.execution[0]['queryState']['activeQueries']=1;self.assertFalse(self.valid())
    def test_unknown_query_coverage(self):self.execution[0]['queryState']['uncertain']=True;self.assertFalse(self.valid())
    def test_predication(self):self.execution[0]['predicated']=True;self.assertFalse(self.valid())


if __name__=='__main__':unittest.main()
