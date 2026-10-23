import unittest
from afw_blur_report import blur_validation,V1,V2,V3
from afw_engine_eye_report import fields


def logs():
    a=['AFW Blur V1 ready=true kernels=exact_bytecode tiled=16x16 output=both_eyes matched=disabled compile=build_time axis=vertical build=V57'];b=[]
    w,h=5156,2578
    for p in range(4):
        for e in range(2):
            for i in range(3):
                seq=100+p*100+e*10+i;enabled=p in (1,2)
                b.append(f'AFW Attribution frame seq={seq} eye={e} phase={p} attempt=0 valid=1')
                for axis in (0,1):
                    native=w*((h+231)//232) if axis else ((w+231)//232)*h
                    issued=((w+15)//16)*((h+15)//16) if enabled and axis==1 else native
                    a.append(f'AFW Blur sample seq={seq} eye={e} phase={p} attempt=0 trace=true candidate={str(enabled).lower()} enabled={str(enabled).lower()} axis={axis} tagged=2 seen=1 qualified=1 replaced={int(enabled and axis==1)} rejected=0 width={w} height={h} pixels={w*h} nativeGroups={native} issuedGroups={issued} restored=true')
    a.extend(['AFW EngineEye phase=0 attempt=0 seq=1','AFW SceneCompare phase=0 attempt=0 seq=1000'])
    for p in (*range(4),*range(20,24)):
        for e in (0,1):
            for i in range(6):
                seq=10000+p*100+e*10+i;enabled=p in (1,2);candidate=p>=20 or enabled
                a.append(f'AFW SceneEye sample seq={seq} eye={e} phase={p} attempt=0 candidate={str(candidate).lower()}')
                for axis in (0,1):
                    native=w*((h+231)//232) if axis else ((w+231)//232)*h
                    issued=((w+15)//16)*((h+15)//16) if enabled and axis==1 else native
                    a.append(f'AFW Blur sample seq={seq} eye={e} phase={p} attempt=0 trace=false candidate={str(candidate).lower()} enabled={str(enabled).lower()} axis={axis} tagged=2 seen=1 qualified=1 replaced={int(enabled and axis==1)} rejected=0 width={w} height={h} pixels={w*h} nativeGroups={native} issuedGroups={issued} restored=true')
    return '\n'.join(a),'\n'.join(b)


class BlurTests(unittest.TestCase):
    def test_padded_constant_receipts(self):
        a,b=logs();a=a.replace(V1,V3).replace('restored=true','restored=true bound=true closed=true observed=1 world=0 afterWorld=1 beforeWorld=0 identityRejected=0 outsidePlayer=0')
        metadata=[]
        for line in a.splitlines():
            if 'AFW Blur sample ' not in line:continue
            f=fields(line);axis=int(f['axis']);w,h=int(f['width']),int(f['height'])
            identity=' '.join(k+'='+f[k] for k in ('seq','eye','phase','attempt','trace','axis'))
            metadata.append(f'AFW Blur resources {identity} reason=0 cbBytes=64 groupsX={w if axis else (w+231)//232} groupsY={(h+231)//232 if axis else h} groupsZ=1 width={w} height={h} mainWidth={w} mainHeight={h}')
        full=a+'\n'+'\n'.join(metadata)
        for size in (16,32,64,256):self.assertTrue(blur_validation(full.replace('cbBytes=64','cbBytes='+str(size)),b,0)['valid'])
        for old,new in [('cbBytes=64','cbBytes=8'),('cbBytes=64','cbBytes=17'),('reason=0','reason=10'),('groupsZ=1','groupsZ=2'),('mainWidth=5156','mainWidth=100'),('groupsX=23','groupsX=24')]:
            with self.subTest(new=new):
                self.assertNotEqual(full.replace(old,new,1),full)
                self.assertFalse(blur_validation(full.replace(old,new,1),b,0)['valid'])
        self.assertFalse(blur_validation(a,b,0)['valid'])
        self.assertFalse(blur_validation(full+'\n'+metadata[0],b,0)['valid'])
    def test_player_scope(self):
        a,b=logs();a=a.replace(V1,V2).replace('restored=true','restored=true bound=true closed=true observed=1 world=0 afterWorld=1 beforeWorld=0 identityRejected=0 outsidePlayer=0')
        self.assertTrue(blur_validation(a,b,0)['valid'])
        for old,new in [('bound=true','bound=false'),('closed=true','closed=false'),('observed=1','observed=0'),('afterWorld=1','afterWorld=0'),('beforeWorld=0','beforeWorld=1'),('identityRejected=0','identityRejected=1'),('world=0','world=-1')]:
            with self.subTest(new=new):self.assertFalse(blur_validation(a.replace(old,new,1),b,0)['valid'])
        self.assertFalse(blur_validation(a.replace(' bound=true','',1),b,0)['valid'])
    def test_unreached_filter_is_invalid(self):
        a,b=logs();self.assertFalse(blur_validation(a.replace('seen=1','seen=0').replace('qualified=1','qualified=0').replace('replaced=1','replaced=0'),b,0)['valid'])
    def test_valid(self):
        r=blur_validation(*logs(),0);self.assertTrue(r['valid'],r['invalidReasons']);self.assertEqual(r['frames'],24)
    def test_invalid_receipts(self):
        a,b=logs()
        for old,new in [('enabled=true','enabled=false'),('seen=1','seen=2'),('qualified=1','qualified=0'),('replaced=1','replaced=0'),('rejected=0','rejected=1'),('width=5156','width=5155'),('height=2578','height=0'),('pixels=13292168','pixels=1'),('restored=true','restored=false'),('tagged=2','tagged=0')]:
            with self.subTest(new=new):
                self.assertNotEqual(a.replace(old,new,1),a)
                self.assertFalse(blur_validation(a.replace(old,new,1),b,0)['valid'])
    def test_missing_duplicate_and_matched(self):
        a,b=logs();line=a.splitlines()[1]
        for text in (a.replace(line,'',1),a+'\n'+line,a+'\n'+line.replace('phase=0','phase=20').replace('enabled=false','enabled=true')):
            self.assertFalse(blur_validation(text,b,0)['valid'])

if __name__=='__main__':unittest.main()
