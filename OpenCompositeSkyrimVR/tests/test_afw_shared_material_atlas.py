import copy
import unittest
from afw_shared_material_atlas import EXACT_COLOR_TARGETS, ROLES, accept_atlases, census_records


class AtlasAcceptance(unittest.TestCase):
    def setUp(self):
        self.expected={('run',f):{role:dict(draws=1,targets={},issues=[],allocations=1,bytes=128)
                                 for role in ROLES} for f in (1,2)}
        self.events=[]
        for _,f in self.expected:
            self.events.append(('run',dict(event='color_sequence',frame=f,boundary='first_consumer',
                readbackBudgetAvailable=True,results=[dict(target=t,eye=e,available=True,
                    comparison=dict(available=True,changedBytes=0)) for t in EXACT_COLOR_TARGETS for e in (0,1)])))
            for role,event in ROLES.items():
                owner=dict(failure='',draws=1,images=1,allocationCount=1,bytes=128,previousLayoutBytes=256,
                    storageLayout='shared_native_address_atlas',initialClears=0,nativeColorSeeds=0,
                    oneCameraPerImage=False,oneCameraPerDraw=True,disjointEyeRegions=True,
                    nativePixelShaderPreserved=True,nativeMaterialInputsPreserved=True)
                self.events.append(('run',dict(event=event,frame=f,**{'owner' if role=='ui' else 'report':owner})))
    def result(self):return accept_atlases(self.expected,self.events,True)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_missing(self):self.events.pop();self.assertFalse(self.result())
    def test_duplicate(self):self.events.append(copy.deepcopy(self.events[0]));self.assertFalse(self.result())
    def test_size(self):self.events[1][1]['report']['bytes']+=1;self.assertFalse(self.result())
    def test_allocations(self):self.events[1][1]['report']['allocationCount']=2;self.assertFalse(self.result())
    def test_native_import(self):self.events[1][1]['report']['nativeColorSeeds']=1;self.assertFalse(self.result())
    def test_camera_isolation(self):self.events[1][1]['report']['disjointEyeRegions']=False;self.assertFalse(self.result())
    def test_failed_pipeline(self):self.assertFalse(accept_atlases(self.expected,self.events,False)['complete'])
    def test_color_mismatch(self):self.events[0][1]['results'][0]['comparison']['changedBytes']=1;self.assertFalse(self.result())
    def test_color_missing_eye(self):self.events[0][1]['results'].pop();self.assertFalse(self.result())
    def test_original_descriptors(self):
        records=[dict(event='resource',id=i,kind=3,width=16,height=8,format=28,
                      arraySize=1,mips=1,samples=1,quality=0) for i in range(1,10)]
        records += [dict(event='frame_begin',frame=1,phase=4),
            dict(event='native_targets',frame=1,slots=[dict(kind=0,target=1,resource=1),
                dict(kind=0,target=14,resource=9),dict(kind=1,target=0,resource=10)]),
            dict(event='state',id=1,kind='raster',depth=dict(resource=10),outputs=[dict(resource=i) for i in range(1,9)]),
            dict(event='command',frame=1,state=1,kind=2)]
        row=census_records(records,'run')['run',1]['material']
        self.assertEqual((row['draws'],row['allocations'],row['bytes'],row['issues']),(1,8,4096,[]))


if __name__=='__main__':unittest.main()
