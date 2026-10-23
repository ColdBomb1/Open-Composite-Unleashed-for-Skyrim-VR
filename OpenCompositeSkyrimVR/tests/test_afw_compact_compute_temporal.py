import copy
import unittest

from afw_compact_compute_temporal import summarize


def pair():
    rows=[]
    for frame,mask in ((10,4),(11,5)):
        for kernel,n,targets in (('burley_sss',1,['sss_temporary']),('deferred_composite',3,[1,mask,7])):
            rows.append(dict(event='connected_compute',frame=frame,kernel=kernel,success=True,outputTargets=targets,
                nativeSeedTargets=[] if n==1 else [7],connectedInputTargets=[dict(kind=0,target=1)] if n==1 else [],
                results=[dict(output=i,eye=e,available=True,comparison=dict(available=True)) for i in range(n) for e in (0,1)]))
        rows.append(dict(event='depth_stream_end',frame=frame,report=dict(computeNativeSeedImages=1,
            computeEvents=[dict(kernel=k,success=True) for k in ('burley_sss','deferred_composite')])))
    return rows


class ComputeReportTests(unittest.TestCase):
    def test_complete_pair(self):
        r=summarize(pair())
        self.assertTrue(r['allExpectedComparisonsAvailable'] and r['bothTemporalMasksCompared'] and r['mainColorIndependent'])
        self.assertFalse(r['wholePipelineReady'] or r['performanceMeasured'])

    def test_only_one_frame(self):
        self.assertFalse(summarize(pair()[:3])['allExpectedComparisonsAvailable'])

    def test_missing_comparison(self):
        rows=pair();rows[1]['results'].pop()
        self.assertFalse(summarize(rows)['allExpectedComparisonsAvailable'])

    def test_duplicate_eye(self):
        rows=pair();rows[1]['results'][1]=copy.deepcopy(rows[1]['results'][0])
        self.assertFalse(summarize(rows)['allExpectedComparisonsAvailable'])

    def test_unavailable_image(self):
        rows=pair();rows[1]['results'][0]['comparison']['available']=False
        self.assertFalse(summarize(rows)['allExpectedComparisonsAvailable'])

    def test_rejection_preserved(self):
        rows=pair();rows.pop(1);rows[1]['report']['computeEvents'][1].update(success=False,reason='compute_output_target')
        r=summarize(rows)
        self.assertFalse(r['allExpectedComparisonsAvailable'])
        self.assertEqual(r['failures'][0]['reason'],'compute_output_target')

    def test_same_mask_does_not_cover_pair(self):
        rows=pair();rows[4]['outputTargets'][1]=4
        self.assertFalse(summarize(rows)['bothTemporalMasksCompared'])

    def test_native_main_seed_is_not_independent(self):
        rows=pair();rows[0]['nativeSeedTargets']=[1];rows[0]['connectedInputTargets']=[]
        self.assertFalse(summarize(rows)['mainColorIndependent'])


if __name__=='__main__':unittest.main()
