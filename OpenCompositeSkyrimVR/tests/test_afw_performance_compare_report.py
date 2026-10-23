import unittest
from afw_performance_compare_report import report, STAGES

def fixture(build="V69"):
    stages=STAGES if build in ('V71','V72','V73','V74','V75','V76') else STAGES[:17] if build=="V70" else STAGES[:14]
    inp='AFW RuntimeEye V1 ready=true isolation=0 warp=1 preparation=1 build=V62\n'
    if build=='V76':inp+='AFW RenderPass V76 ready=true diagnosticOnly=1 coreMarkersUnchanged=1 policyChanges=0\n'
    for eye in (0,1):
        inp+=f'AFW RuntimeEye sample eye={eye} restored=true policy=true stateFailures=0 sceneMono=300 sceneConfirmed=300\n'
    back=''
    for phase in range(4):
        native=phase in (0,3)
        for eye in (0,1):
            exclusive={s:0.0 for s in stages}
            exclusive.update(render=10 if native else 6,compositor=1,pacing=2)
            if not native: exclusive.update(cache=.5,history_kernel=1,native_hands=.25,output=.25)
            total=sum(exclusive.values());seq=phase*2+eye+1
            back+=f'AFW Compare frame phase={phase} seq={seq} eye={eye} mode={"native" if native else "afw"} valid=1 renderMs={exclusive["render"]+2} totalMs={total} pacingMs=2 build={build}\n'
            for s in stages:
                calls=0 if native else dict(cache=2,history_kernel=2,current_eye=1,temporal_eye=1,output=1,native_hands=1).get(s,0)
                if not native and build in ('V70','V71','V72','V73','V74','V75','V76'): calls={'history_kernel':1,'current_copy':1,'camera_motion':1,'cache_textures':2}.get(s,calls)
                if not native and build in ('V71','V72','V73','V74','V75','V76') and s=='depth_extract': calls=2
                back+=f'AFW Compare stage phase={phase} seq={seq} eye={eye} stage={s} exclusiveMs={exclusive[s]} inclusiveMs={exclusive[s]} calls={calls}\n'
    back+=f'AFW Compare phase=4 mode=afw complete=1 aborted=0 build={build}\n'
    if build in ('V72','V73','V74','V75','V76'):
        inp+='AFW PlayerMask V72 seq=3 scopeOnly=1 capture=0 legacyPlanes=0\n'
        for eye in (0,1):back+=f'AFW PlayerMask V72 seq=3 eye={eye} scopeOnly=1 nativeReady=1 legacyResolveAllowed=0\n'
    if build in ('V74','V75','V76'):back+=f'AFW Compare capture records=8 dropped=0 deferred=1 build={build}\n'
    if build in ('V75','V76'):
        for eye in (0,1):back+=f'AFW native world V75 eye={eye} specialized=1\n'
    return inp,back

class ComparisonReportTests(unittest.TestCase):
    def test_v76_keeps_core_stages_and_requires_profiler(self):
        a,b=fixture('V76');r=report(a,b,minimum=1)
        self.assertTrue(r['validComparison'],r)
        self.assertEqual(r['means'],report(*fixture('V75'),minimum=1)['means'])
        self.assertFalse(report(a.replace('policyChanges=0','policyChanges=1'),b,minimum=1)['validComparison'])
    def result(self,change=lambda x:x):
        a,b=fixture();return report(a,change(b),minimum=1)
    def test_net_includes_all_work(self):
        r=self.result();self.assertTrue(r['validComparison'],r)
        self.assertTrue(r['stablePhaseMeans']);self.assertEqual(r['afwDriftPercent'],0)
        self.assertEqual(r['stabilityWarnings'],[])
        self.assertEqual(r['means']['native']['renderMs'],10)
        self.assertEqual(r['means']['native']['totalMs'],11)
        self.assertEqual(r['means']['afw']['totalMs'],9)
        self.assertEqual(r['renderingSavedMs'],4)
        self.assertEqual(r['additionalCompositorMs'],2)
        self.assertAlmostEqual(r['netSavingPercent'],200/11)
    def test_incomplete(self): self.assertFalse(self.result(lambda b:b.replace('complete=1','complete=0'))['validComparison'])
    def test_abort(self): self.assertFalse(self.result(lambda b:b.replace('aborted=0','aborted=1'))['validComparison'])
    def test_quota(self): self.assertFalse(report(*fixture())['validComparison'])
    def test_wrong_mode(self): self.assertFalse(self.result(lambda b:b.replace('mode=native','mode=afw',1))['validComparison'])
    def test_missing_stage(self): self.assertFalse(self.result(lambda b:b.replace('stage=cache','stage=unknown',1))['validComparison'])
    def test_native_contamination(self):
        self.assertFalse(self.result(lambda b:b.replace('stage=cache exclusiveMs=0.0 inclusiveMs=0.0 calls=0','stage=cache exclusiveMs=0.0 inclusiveMs=0.0 calls=1',1))['validComparison'])
    def test_sum(self): self.assertFalse(self.result(lambda b:b.replace('totalMs=13.0','totalMs=14.0',1))['validComparison'])
    def test_pacing(self): self.assertFalse(self.result(lambda b:b.replace('pacingMs=2','pacingMs=3',1))['validComparison'])
    def test_nan(self): self.assertFalse(self.result(lambda b:b.replace('totalMs=13.0','totalMs=nan',1))['validComparison'])
    def test_duplicate(self): self.assertFalse(self.result(lambda b:b+b)['validComparison'])
    def test_missing_pipeline(self): self.assertFalse(self.result(lambda b:b.replace('calls=2','calls=1'))['validComparison'])
    def test_v70_copy(self):
        r=report(*fixture('V70'),minimum=1);self.assertTrue(r['validComparison'],r)
        self.assertEqual(r['build'],'V70')
    def test_v72(self):
        r=report(*fixture('V72'),minimum=1);self.assertTrue(r['validComparison'],r)
        self.assertEqual(r['build'],'V72')
    def test_v71(self):
        r=report(*fixture('V71'),minimum=1);self.assertTrue(r['validComparison'],r)
    def test_v73_preserves_v72_mask_contract(self):
        a,b=fixture('V73');r=report(a,b,minimum=1)
        self.assertTrue(r['validComparison'],r);self.assertEqual(r['build'],'V73')
        self.assertFalse(report(a.replace('legacyPlanes=0','legacyPlanes=1'),b,minimum=1)['validComparison'])
    def test_v75_preserves_measurement_contract(self):
        a,b=fixture('V75');r=report(a,b,minimum=1)
        self.assertTrue(r['validComparison'],r)
        self.assertFalse(report(a,b.replace('build=V75','build=V74',1),minimum=1)['validComparison'])
        self.assertFalse(report(a,b.replace('deferred=1','deferred=0'),minimum=1)['validComparison'])
        self.assertFalse(report(a,b.replace('legacyResolveAllowed=0','legacyResolveAllowed=1'),minimum=1)['validComparison'])
        self.assertFalse(report(a,b.replace('specialized=1','specialized=0'),minimum=1)['validComparison'])
    def test_v74_capture_and_separate_counters(self):
        a,b=fixture('V74');base=report(a,b,minimum=1)
        self.assertTrue(base['validComparison'],base)
        b=b.replace('records=8','records=9')+'AFW Work frame phase=1 seq=99 eye=0 mode=afw valid=1 countersValid=1 excludedFromTiming=1 build=V74\n'
        self.assertEqual(report(a,b,minimum=1),base)
        self.assertFalse(report(a,b.replace('dropped=0','dropped=1'),minimum=1)['validComparison'])
        self.assertFalse(report(a,b.replace('records=9','records=8'),minimum=1)['validComparison'])
        self.assertFalse(report(a,b.replace('AFW Compare capture','ignored capture'),minimum=1)['validComparison'])
    def test_v72_needs_optimized_producer(self):
        a,b=fixture('V72');self.assertFalse(report(a.replace('legacyPlanes=0','legacyPlanes=1'),b,minimum=1)['validComparison'])
    def test_v72_needs_both_native_masks(self):
        a,b=fixture('V72');self.assertFalse(report(a,b.replace('eye=1 scopeOnly=1 nativeReady=1','eye=1 scopeOnly=1 nativeReady=0'),minimum=1)['validComparison'])
    def test_v71_missing_depth(self):
        a,b=fixture('V71');b=b.replace('stage=depth_extract exclusiveMs=0.0 inclusiveMs=0.0 calls=2','stage=depth_extract exclusiveMs=0.0 inclusiveMs=0.0 calls=0')
        self.assertFalse(report(a,b,minimum=1)['validComparison'])
    def test_v70_missing_copy_rejected(self):
        a,b=fixture('V70');b=b.replace('stage=current_copy exclusiveMs=0.0 inclusiveMs=0.0 calls=1','stage=current_copy exclusiveMs=0.0 inclusiveMs=0.0 calls=0')
        self.assertFalse(report(a,b,minimum=1)['validComparison'])
    def test_build(self): self.assertFalse(self.result(lambda b:b.replace('build=V69','build=V68',1))['validComparison'])
    def test_rejected_not_in_average(self):
        r=self.result(lambda b:b+'AFW Compare frame phase=1 seq=99 eye=0 mode=afw valid=0 reason=disjoint build=V69\n')
        self.assertTrue(r['validComparison'],r);self.assertEqual(r['validFrames'],8)
    def test_drift(self):
        a,b=fixture();lines=[]
        for line in b.splitlines():
            if 'phase=3 ' in line:
                for key in ('renderMs','totalMs','pacingMs','exclusiveMs','inclusiveMs'):
                    import re
                    line=re.sub(r'\b'+key+r'=([\d.]+)',lambda m:key+'='+str(float(m[1])*1.5),line)
            lines.append(line)
        r=report(a,'\n'.join(lines),minimum=1)
        self.assertFalse(r['validComparison']);self.assertIn('Native controls drift by more than 10 percent',r['invalidReasons'])
        self.assertNotIn('netSavingPercent',r)
        self.assertFalse(r['stablePhaseMeans'])
    def test_afw_drift_flag_does_not_discard_or_reweight_samples(self):
        import re
        a,b=fixture();lines=[]
        for line in b.splitlines():
            if 'phase=2 ' in line:
                for key in ('renderMs','totalMs','pacingMs','exclusiveMs','inclusiveMs'):
                    line=re.sub(r'\b'+key+r'=([\d.]+)',lambda m:key+'='+str(float(m[1])*1.5),line)
            lines.append(line)
        r=report(a,'\n'.join(lines),minimum=1)
        self.assertTrue(r['validComparison'],r)
        self.assertFalse(r['stablePhaseMeans']);self.assertAlmostEqual(r['afwDriftPercent'],40)
        self.assertEqual(len(r['stabilityWarnings']),1)
        self.assertEqual(r['validFrames'],8);self.assertEqual(r['means']['afw']['totalMs'],11.25)
        self.assertEqual(r['nativeDriftPercent'],0)
    def test_missing_afw_phase_is_not_stable(self):
        a,b=fixture();b='\n'.join(line for line in b.splitlines() if 'phase=2 ' not in line)
        r=report(a,b,minimum=1)
        self.assertFalse(r['validComparison']);self.assertFalse(r['stablePhaseMeans'])
        self.assertIsNone(r['afwDriftPercent'])
if __name__=='__main__':unittest.main()
