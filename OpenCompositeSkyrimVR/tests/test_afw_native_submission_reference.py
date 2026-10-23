import unittest
import afw_native_submission_reference as subject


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


class SubmissionConsumer(unittest.TestCase):
    def setUp(self):
        import hashlib,tempfile
        from pathlib import Path
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.base=subject.BASE;subject.BASE=Path(self.temp.name);self.addCleanup(setattr,subject,'BASE',self.base)
        directory=subject.BASE/'runtime'/'run'/'submission-frames';directory.mkdir(parents=True)
        self.rows=[];self.execution=[]
        for frame in range(100,104):
            self.execution.append(dict(event='frame_begin',frame=frame,phase=3,control=frame+7))
            self.execution.append(dict(event='finished_boundary',frame=frame,phase=3,control=frame+8,renderBeginControl=frame+7))
            for eye in (0,1):
                self.rows.append(('run',dict(event='finished_pair_submit_eye',frame=frame,control=frame+8,eye=eye,
                    copiedBeforeNativeSubmit=True,nativeBoundaryReference=True,argumentsUnchanged=True,nativeResult=0,displayed=False,xrProjectionValidated=False)))
                self.execution.append(dict(event='finished_pair_submit_guard',frame=frame,control=frame+8,eye=eye,
                    queryState=dict(tracked=True,entriesKnown=True,activeQueries=0,failed=False,uncertain=False),predicated=False))
            self.rows.append(('run',dict(event='finished_pair_submit_closed',frame=frame,control=frame+8,complete=True)))
            if frame>=102:
                planes=[];pairs=[]
                for eye in (0,1):
                    payload=bytes([frame,eye,0,255]);digest=hashlib.sha256(payload).hexdigest()
                    for role in ('pair','native','native_boundary'):
                        name=f'{frame}-{eye}-{role}.bin';(directory/name).write_bytes(payload)
                        planes.append(dict(eye=eye,role=role,file=name,width=1,height=1,bytes=4,sha256=digest))
                    pairs.append(dict(eye=eye,sha256=digest))
                self.rows.append(('run',dict(event='finished_frame_pair_files',frame=frame,sourceEye=frame%2,width=1,height=1,planes=pairs)))
                self.rows.append(('run',dict(event='finished_pair_submit_files',frame=frame,control=frame+8,sourceEye=frame%2,afterCaptureFrame=103,planes=planes)))
    def valid(self):return subject.submission_evidence(self.rows,self.execution)['complete']
    def event(self,name):return next(r for _,r in self.rows if r['event']==name)
    def test_valid(self):self.assertTrue(self.valid())
    def test_completion_owns_counter(self):
        self.assertNotEqual(self.execution[0]['control'],self.execution[1]['control']);self.assertTrue(self.valid())
    def test_missing_completion(self):self.execution.pop(1);self.assertFalse(self.valid())
    def test_wrong_begin_witness(self):self.execution[1]['renderBeginControl']+=1;self.assertFalse(self.valid())
    def test_missing_eye(self):self.rows.pop(0);self.assertFalse(self.valid())
    def test_wrong_order(self):self.rows[0],self.rows[1]=self.rows[1],self.rows[0];self.assertFalse(self.valid())
    def test_wrong_control(self):self.rows[0][1]['control']+=1;self.assertFalse(self.valid())
    def test_failed_submit(self):self.rows[0][1]['nativeResult']=101;self.assertFalse(self.valid())
    def test_replaced_arguments(self):self.rows[0][1]['argumentsUnchanged']=False;self.assertFalse(self.valid())
    def test_after_submit_copy(self):self.rows[0][1]['copiedBeforeNativeSubmit']=False;self.assertFalse(self.valid())
    def test_incomplete_retirement(self):self.event('finished_pair_submit_closed')['complete']=False;self.assertFalse(self.valid())
    def test_unsafe_query(self):self.execution[2]['queryState']['activeQueries']=1;self.assertFalse(self.valid())
    def test_predicated_copy(self):self.execution[2]['predicated']=True;self.assertFalse(self.valid())
    def test_bad_pair_bytes(self):self.event('finished_frame_pair_files')['planes'][0]['sha256']='bad';self.assertFalse(self.valid())
    def test_bad_native_bytes(self):
        plane=self.event('finished_pair_submit_files')['planes'][1]
        (subject.BASE/'runtime'/'run'/'submission-frames'/plane['file']).write_bytes(b'bad!');self.assertFalse(self.valid())
    def test_missing_frames(self):self.execution=[r for r in self.execution if r['event']!='frame_begin'];self.assertFalse(self.valid())
    def test_wrong_source_eye(self):self.event('finished_pair_submit_files')['sourceEye']=2;self.assertFalse(self.valid())
    def test_wrong_dimensions(self):self.event('finished_pair_submit_files')['planes'][0]['width']=2;self.assertFalse(self.valid())
    def test_different_history_is_recorded_separately(self):
        import hashlib
        row=self.event('finished_pair_submit_files');eye=row['sourceEye']
        for plane in row['planes']:
            if plane['eye']==eye and plane['role'] in ('native','native_boundary'):
                payload=b'diff';(subject.BASE/'runtime'/'run'/'submission-frames'/plane['file']).write_bytes(payload)
                plane['sha256']=hashlib.sha256(payload).hexdigest()
        report=subject.submission_evidence(self.rows,self.execution)
        self.assertTrue(report['complete']);self.assertFalse(report['saved'][0]['privateMatchesNative'][eye])
    def test_missing_native_boundary(self):
        self.event('finished_pair_submit_files')['planes'].pop();self.assertFalse(self.valid())
    def test_reference_flag_required(self):
        self.event('finished_pair_submit_eye')['nativeBoundaryReference']=False;self.assertFalse(self.valid())
    def test_wrong_saved_frame(self):self.event('finished_pair_submit_files')['frame']-=1;self.assertFalse(self.valid())


if __name__=='__main__':unittest.main()
