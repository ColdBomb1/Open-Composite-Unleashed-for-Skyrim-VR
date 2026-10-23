import unittest
from afw_post_budget_report import report,WANTED
from afw_render_only_report import MODES
from test_afw_render_only_report import fixture as render_fixture
from test_afw_post_draw_report import fixture as post_fixture

def fixture():
    b,i=render_fixture();lines=b.splitlines()
    for p in range(6):
        total=19 if p in (0,5) else 12 if p in (1,4) else 12.1
        for o in range(321,513):
            lines.append(f'AFW RenderTiming V122 sample seq={p*1000+o} mode={MODES[p]} phase={p} ordinal={o} valid=1 disjoint=0 markers=481 reason=0 engineMs={total-.2} boundaryCopiesMs=0 reconstructionMs=0 uploadsMs=.2 totalMs={total} reference=ordinary_native settle=0')
    instrumented={p*1000+o for p in range(6) for o in WANTED}
    b='\n'.join(x+' postAudit='+str(int(int(x.split('seq=')[1].split()[0]) in instrumented)) if 'AFW RenderTiming ' in x else x for x in lines)
    states,*_=post_fixture();states=states.split('AFW PostFrame V85 ')[0].replace('observed=1','observed=72')
    i+='\n'+states
    i+='''AFW DrawObject V84 id=1 kind=2 name=postPS width=0 height=0 format=0 bind=0
AFW DrawObject V84 id=2 kind=4 name=output width=3647 height=3647 format=28 bind=40
AFW DrawCall V84 id=1 kind=0 vs=0 ps=1 gs=0 rt=2 ds=0 observed=72 elements=432 instances=72 indirect=0
AFW DrawLedger V84 objects=2 draws=1 events=72 failures=0 complete=1
AFW CopyResource V81 id=1 dimension=3 width=3647 height=3647 depth=0 format=28 mips=1 array=1 samples=1 bind=40 usage=0 misc=0 cpu=0 name=output
AFW CopyResource V81 id=2 dimension=3 width=3647 height=3647 depth=0 format=28 mips=1 array=1 samples=1 bind=40 usage=0 misc=0 cpu=0 name=input
AFW CopyCall V81 id=1024 kind=1 src=2 dst=1 srcSub=0 dstSub=0 offset=0,0,0 hasBox=0 box=0,0,0,0,0,0 module=SkyrimVR.exe rva=1 flags=0 observed=72
AFW CopyBinding V81 shader=42 kind=0 slot=0 resource=2 format=28 dimension=4 range=0,1,0,0,0,0
AFW CopyLedger V81 resources=2 copies=1 bindings=1 failures=0 copyEvents=72 computeEvents=72 complete=1
AFW RenderCatalog V79 id=42 bytes=400 hash=123 label=post name=bloom groups=8,8,1 bindings=source
'''
    frame=event=0
    for p in range(6):
        mode=0 if p in (0,5) else 1 if p in (1,4) else 2
        for o in sorted(WANTED):
            seq=p*1000+o;eye=seq%2;frame+=1
            b+=f'\nAFW PostExclude V123 seq={seq} eye={eye} phase={p} mode={mode} ordinal={o}'
            i+=f'AFW PostFrame V123 seq={seq} eye={eye} phase={p} mode={mode} ordinal={o} valid=true disjoint=false reason=0 events=4 totalMs=.8 exclusiveMs=.5 unattributedMs=.3\n'
            for n,stage,key,parent,inc,exc in ((0,28,1,4294967295,.5,.1),(1,27,42,0,.1,.1),(2,31,1,0,.2,.2),(3,29,1024,0,.1,.1)):
                i+=f'AFW PostCost V123 seq={seq} event={n} stage={stage} id={key} parent={parent} inclusiveMs={inc} exclusiveMs={exc}\n'
            i+=f'AFW PostFrame V85 id={frame} seq={seq} eye={eye} events=3\n'
            for ordinal,stage,key,state in ((2,27,42,0),(3,31,1,1),(5,29,1024,0)):
                event+=1;i+=f'AFW PostEvent V85 id={event} frame={frame} ordinal={ordinal} stage={stage} key={key} state={state}\n'
    i+='AFW PostLedger V85 states=1 frames=72 events=216 calls=72 failures=0 complete=1\nAFW PostAudit V123 complete=1 frames=72 results=72 failures=0 worldIncluded=0 policyChanges=0 ordinaryFramesInstrumented=0\n'
    return b,i

class Reports(unittest.TestCase):
    def test_complete_and_excludes_diagnostic_frames(self):
        r=report(*fixture());self.assertTrue(r['complete'],r['reasons'])
        self.assertEqual(r['renderOnly']['rejected']['post_audit'],72)
        self.assertEqual(r['renderOnly']['comparison']['nativeIntervalMs'],19)
        self.assertEqual(len(r['ranked']['render_only_solid']),4)
        self.assertEqual(r['ranked']['render_only_solid'][0]['stage'],'game_draws')
        self.assertFalse(r['savingsCapEstablished']);self.assertFalse(r['appGPUBusyTime'])
    def reject(self,old,new,backend=False):
        b,i=fixture();r=report(b.replace(old,new,1) if backend else b,i if backend else i.replace(old,new,1))
        self.assertFalse(r['complete'],r);self.assertIsNone(r['renderOnly']['comparison'])
    def test_excluded_in_ordinary_timings(self):self.reject('postAudit=1','postAudit=0',True)
    def test_nested_double_count_rejected(self):self.reject('inclusiveMs=0.5 exclusiveMs=0.1','inclusiveMs=0.5 exclusiveMs=0.5')
    def test_corrupted_query_rejected(self):self.reject('disjoint=false','disjoint=true')
    def test_missing_resource_rejected(self):self.reject('src=2 dst=1','src=200 dst=1')
    def test_parent_order_rejected(self):self.reject('parent=4294967295','parent=8')
    def test_incomplete_or_overflow_rejected(self):self.reject('frames=72 results=72 failures=0','frames=72 results=72 failures=1')
    def test_changed_native_resolution_rejected(self):self.reject('source=3647x3647','source=3560x3560',True)
    def test_state_identity_rejected(self):self.reject('kind=1 slot=0 resource=1','kind=1 slot=0 resource=2')

if __name__=='__main__':unittest.main()
