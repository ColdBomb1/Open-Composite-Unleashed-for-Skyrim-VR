import unittest
import afw_water_refraction_evidence as subject


class SameFrameCompletion(unittest.TestCase):
    def setUp(self):
        self.rows=[('run',dict(event='header',submissionPairDisplay=True,finishedBackgroundRepair=True,submissionHistoryRequired=True))];self.execution=[]
        for frame in range(100,104):
            self.rows += [('run',dict(event='frame_end',frame=frame,colorFrame=True,completionBoundary='final_ui_return')),
                ('run',dict(event='finished_boundary_tail',frame=frame,complete=True,writes=0,commands=5,operations=3))]
            self.execution.append(dict(event='finished_boundary',frame=frame,before=False,sameNativeFrame=True,stage='ISCopyDynamicFetchDisabled',phase=3,
                queryState=dict(tracked=True,entriesKnown=True,activeQueries=0,failed=False,uncertain=False),predicated=False))
    def valid(self):return subject.completion_evidence(self.rows,self.execution)['complete']
    def test_same_frame(self):self.assertTrue(self.valid())
    def test_late_completion(self):self.rows[1][1]['completionBoundary']='next_native_frame';self.assertFalse(self.valid())
    def test_late_write(self):self.rows[2][1]['writes']=1;self.assertFalse(self.valid())
    def test_unclosed_tail(self):self.rows[2][1]['complete']=False;self.assertFalse(self.valid())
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
        self.rows=[('run',dict(event='header',submissionPairDisplay=True,finishedBackgroundRepair=True,submissionHistoryRequired=True))];self.execution=[]
        for frame in range(100,104):
            ready=frame>100
            self.rows.append(('run',dict(event='finished_pair_readiness',frame=frame,historyRequired=True,worldHistory=ready,playerHistory=ready,displayReady=ready)))
            self.execution.append(dict(event='frame_begin',frame=frame,phase=3,control=frame+7))
            self.execution.append(dict(event='finished_boundary',frame=frame,phase=3,control=frame+8,renderBeginControl=frame+7))
            for eye in (0,1):
                self.rows.append(('run',dict(event='finished_pair_submit_eye',frame=frame,control=frame+8,eye=eye,
                    copiedBeforeNativeSubmit=True,nativeBoundaryReference=True,argumentsUnchanged=not ready,submittedPrivatePair=ready,runtimeProjectionMatched=ready,nativeResult=0,displayed=False,xrProjectionValidated=False)))
                self.execution.append(dict(event='finished_pair_submit_guard',frame=frame,control=frame+8,eye=eye,
                    queryState=dict(tracked=True,entriesKnown=True,activeQueries=0,failed=False,uncertain=False),predicated=False))
            fovs=[[-1.4,.9,.95,-1.3],[-.9,1.4,.96,-1.34]]
            if ready:self.rows.append(('run',dict(event='finished_pair_route',frame=frame,control=frame+8,ready=True,wholePairPinned=True,width=1,height=1,expectedFov=fovs,runtimeFov=[x.copy() for x in fovs],colorSpace=0,flags=0)))
            self.rows.append(('run',dict(event='finished_frame_pair',frame=frame,width=1,height=1,fov=fovs)))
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
    def test_missing_eye(self):self.rows.remove(next(r for r in self.rows if r[1]['event']=='finished_pair_submit_eye'));self.assertFalse(self.valid())
    def test_wrong_order(self):
        events=[i for i,r in enumerate(self.rows) if r[1]['event']=='finished_pair_submit_eye'];a,b=events[:2];self.rows[a],self.rows[b]=self.rows[b],self.rows[a];self.assertFalse(self.valid())
    def test_wrong_control(self):self.event('finished_pair_submit_eye')['control']+=1;self.assertFalse(self.valid())
    def test_failed_submit(self):self.event('finished_pair_submit_eye')['nativeResult']=101;self.assertFalse(self.valid())
    def test_missing_replacement(self):next(r for _,r in self.rows if r['event']=='finished_pair_submit_eye' and r['frame']==101)['argumentsUnchanged']=True;self.assertFalse(self.valid())
    def test_after_submit_copy(self):self.event('finished_pair_submit_eye')['copiedBeforeNativeSubmit']=False;self.assertFalse(self.valid())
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
    def test_display_not_requested(self):self.event('header')['submissionPairDisplay']=False;self.assertFalse(self.valid())
    def test_no_private_forward(self):next(r for _,r in self.rows if r['event']=='finished_pair_submit_eye' and r['frame']==101)['submittedPrivatePair']=False;self.assertFalse(self.valid())
    def test_no_runtime_projection_witness(self):next(r for _,r in self.rows if r['event']=='finished_pair_submit_eye' and r['frame']==101)['runtimeProjectionMatched']=False;self.assertFalse(self.valid())
    def test_cold_forward_forbidden(self):self.event('finished_pair_submit_eye')['submittedPrivatePair']=True;self.assertFalse(self.valid())
    def test_no_readiness(self):self.rows=[r for r in self.rows if r[1]['event']!='finished_pair_readiness'];self.assertFalse(self.valid())
    def test_both_histories_required(self):self.event('finished_pair_readiness')['displayReady']=True;self.assertFalse(self.valid())
    def test_world_only_history(self):next(r for _,r in self.rows if r['event']=='finished_pair_readiness' and r['frame']==101)['playerHistory']=False;self.assertFalse(self.valid())
    def test_cold_frame_preserves_arguments(self):self.event('finished_pair_submit_eye')['argumentsUnchanged']=False;self.assertFalse(self.valid())
    def test_projection_difference(self):self.event('finished_pair_route')['runtimeFov'][1][0]+=.001;self.assertFalse(self.valid())
    def test_nonfinite_projection(self):self.event('finished_pair_route')['runtimeFov'][0][0]=float('nan');self.assertFalse(self.valid())
    def test_wrong_projection_source(self):self.event('finished_pair_route')['expectedFov']=[[-1,1,1,-1]]*2;self.assertFalse(self.valid())
    def test_wrong_route_dimensions(self):self.event('finished_pair_route')['width']=2;self.assertFalse(self.valid())
    def test_missing_route(self):self.rows=[r for r in self.rows if r[1]['event']!='finished_pair_route'];self.assertFalse(self.valid())
    def test_unpinned_route(self):self.event('finished_pair_route')['wholePairPinned']=False;self.assertFalse(self.valid())
    def test_unsupported_flags(self):self.event('finished_pair_route')['flags']=2;self.assertFalse(self.valid())
    def test_linear_color(self):self.event('finished_pair_route')['colorSpace']=2;self.assertFalse(self.valid())
    def test_wrong_saved_frame(self):self.event('finished_pair_submit_files')['frame']-=1;self.assertFalse(self.valid())


class FrameStorage(unittest.TestCase):
    def setUp(self):
        self.rows=[('run',dict(event='header',finishedSourceTransfer=True))]+[('run',dict(event='finished_frame_output',frame=100+i,width=17,height=9,ready=True,
            storageBank=1+i%2,storageReused=i>=2,storageBanks=1 if i==0 else 2,
            storageTextureAllocations=1 if i==0 else 2,storageBytes=17*9*20*(1 if i==0 else 2),snapshotBytes=17*9*4,
            storageOwnedBytes=17*9*4*(1 if i==0 else 2),transferredPlanes=4,transferredBytes=17*9*16)) for i in range(4)]
    def valid(self):return subject.storage_evidence(self.rows)['complete']
    def test_reuse(self):self.assertTrue(self.valid())
    def test_missing_frame(self):self.rows.pop();self.assertFalse(self.valid())
    def test_no_pool_counter(self):self.rows[1][1].pop('storageBanks');self.assertFalse(self.valid())
    def test_growth(self):self.rows[4][1]['storageTextureAllocations']=15;self.assertFalse(self.valid())
    def test_early_overwrite(self):self.rows[2][1]['storageBank']=1;self.assertFalse(self.valid())
    def test_wrong_reuse(self):self.rows[4][1]['storageBank']=1;self.assertFalse(self.valid())
    def test_unbounded_pool(self):self.rows[4][1]['storageBanks']=3;self.assertFalse(self.valid())
    def test_missing_reuse_flag(self):self.rows[3][1]['storageReused']=False;self.assertFalse(self.valid())
    def test_hidden_memory(self):self.rows[3][1]['storageBytes']+=4;self.assertFalse(self.valid())
    def test_hidden_copy(self):self.rows[3][1]['snapshotBytes']+=4;self.assertFalse(self.valid())
    def test_incomplete_output(self):self.rows[3][1]['ready']=False;self.assertFalse(self.valid())

    def test_no_transfer_policy(self):self.rows[0][1]['finishedSourceTransfer']=False;self.assertFalse(self.valid())
    def test_missing_plane(self):self.rows[1][1]['transferredPlanes']=3;self.assertFalse(self.valid())
    def test_wrong_transfer_bytes(self):self.rows[1][1]['transferredBytes']+=4;self.assertFalse(self.valid())
    def test_wrong_owned_bytes(self):self.rows[1][1]['storageOwnedBytes']+=4;self.assertFalse(self.valid())

class WaterEvidence(unittest.TestCase):
    def setUp(self):
        import tempfile,hashlib
        from pathlib import Path
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        original=subject.BASE;subject.BASE=Path(self.temp.name);self.addCleanup(setattr,subject,'BASE',original)
        directory=subject.BASE/'runtime/run/water-evidence';directory.mkdir(parents=True)
        self.rows=[('run',dict(event='header',finishedWaterEvidence=True,finishedWaterRefractionEvidence=True))]
        for i in range(4):
            frame=100+i;eye=i%2
            self.rows += [('run',dict(event='frame_end',frame=frame,colorFrame=True)),('run',dict(event='finished_water_evidence',
                frame=frame,eye=eye,generation=frame+1,width=3,height=2,requested=i>=2,captured=i>=2,
                source='private_material_before_water_blend',nativeInputs=0,renderingChanged=False,readbackDeferred=True,
                coverageChannel=2,coverageThreshold=.0001,diagnosticCopyBytes=96 if i>=2 else 0,
                refractionRequested=True,refractionCaptured=i>=2,refractionSource='owned_water_material_t1_t7'))]
            if i>=2:
                planes=[]
                for name,fmt,data in [('coverage',28,bytes([0,0,255,0])*6),('material',26,bytes(24)),('refraction',26,bytes(24)),('opaque-depth',44,bytes(24))]:
                    file=f'{frame}-{name}.bin';(directory/file).write_bytes(data)
                    planes.append(dict(plane=name,format=fmt,file=file,width=3,height=2,bytes=24,sha256=hashlib.sha256(data).hexdigest()))
                self.rows.append(('run',dict(event='finished_water_evidence_files',frame=frame,eye=eye,generation=frame+1,width=3,height=2,afterCaptureFrame=103,planes=planes)))
    def event(self,name):return next(r for _,r in self.rows if r['event']==name)
    def valid(self):return subject.water_evidence(self.rows)['complete']
    def test_valid(self):self.assertTrue(self.valid())
    def test_required_policy(self):self.event('header')['finishedWaterEvidence']=False;self.assertFalse(self.valid())
    def test_wrong_source(self):self.event('finished_water_evidence')['nativeInputs']=1;self.assertFalse(self.valid())
    def test_early_capture(self):self.event('finished_water_evidence')['captured']=True;self.assertFalse(self.valid())
    def test_eager_readback(self):self.event('finished_water_evidence')['readbackDeferred']=False;self.assertFalse(self.valid())
    def test_early_save(self):self.event('finished_water_evidence_files')['afterCaptureFrame']=102;self.assertFalse(self.valid())
    def test_wrong_generation(self):self.event('finished_water_evidence_files')['generation']+=1;self.assertFalse(self.valid())
    def test_missing_plane(self):self.event('finished_water_evidence_files')['planes'].pop();self.assertFalse(self.valid())
    def test_wrong_format(self):self.event('finished_water_evidence_files')['planes'][0]['format']=26;self.assertFalse(self.valid())
    def test_corrupt_file(self):self.event('finished_water_evidence_files')['planes'][0]['sha256']='bad';self.assertFalse(self.valid())
    def test_escape_path(self):self.event('finished_water_evidence_files')['planes'][0]['file']='../outside.bin';self.assertFalse(self.valid())
    def replace(self,name,data):
        import hashlib
        p=next(p for p in self.event('finished_water_evidence_files')['planes'] if p['plane']==name)
        (subject.BASE/'runtime/run/water-evidence'/p['file']).write_bytes(data);p['sha256']=hashlib.sha256(data).hexdigest()
    def test_refraction_policy(self):self.event('header')['finishedWaterRefractionEvidence']=False;self.assertFalse(self.valid())
    def test_missing_refraction_capture(self):next(r for _,r in self.rows if r['event']=='finished_water_evidence' and r['captured'])['refractionCaptured']=False;self.assertFalse(self.valid())
    def test_wrong_refraction_producer(self):self.event('finished_water_evidence')['refractionSource']='native';self.assertFalse(self.valid())
    def test_copy_accounting(self):next(r for _,r in self.rows if r['event']=='finished_water_evidence' and r['captured'])['diagnosticCopyBytes']=48;self.assertFalse(self.valid())
    def test_empty_coverage(self):self.replace('coverage',bytes(24));self.assertFalse(self.valid())
    def test_nonfinite_material(self):self.replace('material',(0x7c0).to_bytes(4,'little')*6);self.assertFalse(self.valid())

class WaterMotionEye(unittest.TestCase):
    def setUp(self):
        self.rows=[('run',dict(event='header',waterMotionEyeAlias=True))]+[
            ('run',dict(event='frame_end',colorFrame=True,frame=100+i,previousEyeConstants=dict(
                waterCameraBindings=0 if i==0 else 3,waterCameraAliases=0 if i==0 else 6,failure=''))) for i in range(4)]
    def valid(self):return subject.water_motion_evidence(self.rows)['complete']
    def test_valid(self):self.assertTrue(self.valid())
    def test_no_policy(self):self.rows[0][1]['waterMotionEyeAlias']=False;self.assertFalse(self.valid())
    def test_missing_alias(self):self.rows[2][1]['previousEyeConstants']['waterCameraAliases']=0;self.assertFalse(self.valid())
    def test_missing_binding(self):self.rows[2][1]['previousEyeConstants']['waterCameraBindings']=0;self.assertFalse(self.valid())
    def test_failure(self):self.rows[2][1]['previousEyeConstants']['failure']='bad';self.assertFalse(self.valid())
    def test_cold_alias(self):self.rows[1][1]['previousEyeConstants']['waterCameraAliases']=2;self.assertFalse(self.valid())
    def test_missing_frame(self):self.rows.pop();self.assertFalse(self.valid())

if __name__=='__main__':unittest.main()
