import unittest
from afw_water_refraction_evidence import submission_observation_evidence
import test_afw_water_refraction_evidence as fixtures


def rows():
    out=[('run',dict(event='header',observeSavedSubmissionOnly=True))]
    for f in range(4):
        if f>=2:out.append(('run',dict(event='finished_pair_submit_files',frame=f)))
        for eye in (0,1):
            out.append(('run',dict(event='finished_pair_submit_eye',frame=f,eye=eye,
                observationCopies=f>=2,copiedBeforeNativeSubmit=f>=2,nativeBoundaryReference=f>=2,
                observationTextureAllocations=6 if f>=2 else 0,observationCopyCommands=4+2*eye if f>=2 else 0)))
    return out


class ObservationPolicy(unittest.TestCase):
    def test_saved_only(self):
        r=submission_observation_evidence(rows())
        self.assertTrue(r['complete'])
        self.assertEqual((r['observedFrames'],r['framesWithoutCopies']),(2,2))

    def test_unrequested_copies_rejected(self):
        for key,value in [('observationCopies',True),('copiedBeforeNativeSubmit',True),
            ('nativeBoundaryReference',True),('observationTextureAllocations',1),('observationCopyCommands',1)]:
            r=rows();r[1][1][key]=value
            self.assertFalse(submission_observation_evidence(r)['complete'],key)

    def test_saved_frames_still_require_complete_observation(self):
        for key,value in [('observationCopies',False),('copiedBeforeNativeSubmit',False),
            ('nativeBoundaryReference',False),('observationTextureAllocations',0),('observationCopyCommands',0)]:
            r=rows();r[-1][1][key]=value
            self.assertFalse(submission_observation_evidence(r)['complete'],key)

    def test_missing_policy_or_frame_rejected(self):
        r=rows();r[0][1]['observeSavedSubmissionOnly']=False
        self.assertFalse(submission_observation_evidence(r)['complete'])
        r=rows();r.pop();self.assertFalse(submission_observation_evidence(r)['complete'])
        r=rows();r=[(run,v) for run,v in r if v.get('event')!='finished_pair_submit_files']
        self.assertFalse(submission_observation_evidence(r)['complete'])

    def test_legacy_full_observation(self):
        r=rows();r[0][1].pop('observeSavedSubmissionOnly')
        for _,v in r:
            if v['event']=='finished_pair_submit_eye':
                v['copiedBeforeNativeSubmit']=v['nativeBoundaryReference']=True
                v.pop('observationCopies')
        self.assertTrue(submission_observation_evidence(r)['complete'])


class FullSubmissionCollector(unittest.TestCase):
    setUp=fixtures.SubmissionConsumer.setUp
    event=fixtures.SubmissionConsumer.event

    def configure_saved_only(self):
        self.event('header')['observeSavedSubmissionOnly']=True
        for _,r in self.rows:
            if r['event']!='finished_pair_submit_eye':continue
            saved=r['frame']>=102
            r.update(observationCopies=saved,copiedBeforeNativeSubmit=saved,nativeBoundaryReference=saved,
                observationTextureAllocations=6 if saved else 0,observationCopyCommands=4+2*r['eye'] if saved else 0)

    def test_full_collector_accepts_saved_only_references(self):
        self.configure_saved_only()
        self.assertTrue(fixtures.subject.submission_evidence(self.rows,self.execution)['complete'])

    def test_projection_is_still_required_without_copies(self):
        self.configure_saved_only()
        self.event('finished_pair_route')['runtimeFov'][0][0]+=.01
        self.assertFalse(fixtures.subject.submission_evidence(self.rows,self.execution)['complete'])

    def test_late_saved_reference_still_rejected(self):
        self.configure_saved_only()
        self.event('finished_pair_submit_files')['afterCaptureFrame']+=1
        self.assertFalse(fixtures.subject.submission_evidence(self.rows,self.execution)['complete'])


if __name__=='__main__':unittest.main()
