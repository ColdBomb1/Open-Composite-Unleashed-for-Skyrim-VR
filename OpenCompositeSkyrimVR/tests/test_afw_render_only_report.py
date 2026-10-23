import unittest
from afw_render_only_report import report,MODES


def fixture():
    lines=[]
    for p in range(7):
        lines.append(f'AFW RenderCompare V122 phase={p} frames={p*512} mode={MODES[p] if p<6 else MODES[0]} completed={int(p==6)}')
        if p==6:continue
        for eye in (0,1):
            partner='original' if p in (0,5) else 'black_1x1' if p in (1,4) else 'gray_native_grid'
            lines.append(f'AFW RenderOutput V122 phase={p} eye={eye} source=3647x3647 realOutput=3647x3647 fov=-1,1,1,-1 canvas=0 history=0 reconstruction=0 playerSO=0 partner={partner}')
            if p in (1,2,3,4):
                seq=20000+p*1000+eye
                lines.append(f'AFW RenderReceipt V122 seq={seq} eye={eye} phase={p} depthClosed=1 depthObserver=1 depthQualified=0 depthMono=0 depthRetained=20 depthRejected=0 depthFailures=0 world=100 deferred=1 nativeGroups=800 issuedGroups=400 playerColor=3 playerRetainedVertices=0 restored=1')
        total=19.0 if p in (0,5) else 12.0 if p in (1,4) else 12.1
        for ordinal in range(1,321):
            t=1.0 if ordinal<=120 else total
            lines.append(f'AFW RenderTiming V122 sample seq={p*1000+ordinal} mode={MODES[p]} phase={p} ordinal={ordinal} valid=1 disjoint=0 markers=481 reason=0 engineMs={t-.2} boundaryCopiesMs=0 reconstructionMs=0 uploadsMs=.2 totalMs={t} reference=ordinary_native settle={int(ordinal<=120)}')
    return '\n'.join(lines),'AFW FinishedScene V118 native_owner thread=1'


class Reports(unittest.TestCase):
    def test_native_blank_solid_and_settling(self):
        r=report(*fixture());self.assertTrue(r['complete'],r['reasons'])
        self.assertEqual(r['comparison']['nativeIntervalMs'],19)
        self.assertEqual(r['comparison']['blankSavedMs'],7)
        self.assertAlmostEqual(r['comparison']['solidVsBlankCostMs'],.1)
        self.assertEqual(r['rejected']['settling'],720)
        self.assertFalse(r['appGPUBusyTime']);self.assertFalse(r['warpGeneration']);self.assertFalse(r['entireSingleEyePipeline'])
    def test_resolution_or_fov_change_forbids_claim(self):
        b,i=fixture()
        for changed in ('source=3646x3647 realOutput=3646x3647','source=3647x3647 realOutput=3647x3647 fov=-.9,1,1,-1'):
            x=b.replace('source=3647x3647 realOutput=3647x3647 fov=-1,1,1,-1',changed if 'fov=' in changed else changed+' fov=-1,1,1,-1',1)
            r=report(x,i);self.assertFalse(r['complete']);self.assertIsNone(r['comparison'])
    def test_empty_prepass_still_requires_observation(self):
        b,i=fixture();r=report(b.replace('depthObserver=1','depthObserver=0',1),i)
        self.assertFalse(r['complete']);self.assertIn('Uncertified selected rendering',r['reasons'])
    def test_missed_draw_or_so_retention_rejected(self):
        b,i=fixture()
        for a,z in (('depthQualified=0','depthQualified=1'),('playerRetainedVertices=0','playerRetainedVertices=48'),('depthRejected=0','depthRejected=1')):
            self.assertFalse(report(b.replace(a,z,1),i)['complete'])
    def test_stopped_or_incomplete_never_compared(self):
        b,i=fixture()
        for x in (b+'\nAFW RenderOnly V122 STOPPED reason=guard',b.replace('AFW RenderCompare V122 phase=6','unrelated phase=6')):
            r=report(x,i);self.assertFalse(r['complete']);self.assertIsNone(r['comparison'])
    def test_drift_invalidates_comparison(self):
        b,i=fixture();b=b.replace('engineMs=11.8 boundaryCopiesMs=0 reconstructionMs=0 uploadsMs=.2 totalMs=12.0','engineMs=15.8 boundaryCopiesMs=0 reconstructionMs=0 uploadsMs=.2 totalMs=16.0',200)
        r=report(b,i);self.assertTrue(r['driftWarning']);self.assertIsNone(r['comparison'])

if __name__=='__main__':unittest.main()
