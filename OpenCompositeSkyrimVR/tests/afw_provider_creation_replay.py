"""Execute observed provider allocation paths in an isolated CPU emulator.

The installed DLL is DATA, never loaded/executed by the host. Public D3D calls,
heap allocation, and module lookup are modeled. Exact binary locations below
are offline evidence only, not a runtime compatibility patch. We change the
parent's descriptor, not any provider instruction or allocator argument.
"""
from pathlib import Path
import hashlib
import json
import re
import struct

from afw_native_target_replay import primitives
from verify_afw_compact_boundaries import ROOT, sha

OUT = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v149-provider-creation'
RUN = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v148-native-execution/execution-report.json'
DLL = Path('C:/SteamLibrary2/steamapps/common/SkyrimVR/Data/SKSE/Plugins/CommunityShaders.dll')
IDENTITY = '6be2086755ae69390fd956da1cc69719be481560294c8ce99885547a691a40c9'


class Replay:
    def __init__(self, image, parent, shadow, cache=None):
        cs, self.api, self.reg = primitives()
        self.md = cs.Cs(cs.CS_ARCH_X86, cs.CS_MODE_64)
        self.md.detail = True
        self.uc = self.api.Uc(self.api.UC_ARCH_X86, self.api.UC_MODE_64)
        self.uc.mem_map(0, (len(image)+4095)//4096*4096)
        self.uc.mem_write(0, image)
        self.arena, self.stack = 0x20000000, 0x30000000
        self.uc.mem_map(self.arena, 0x200000)
        self.uc.mem_map(self.stack, 0x10000)
        self.next = self.arena+0x10000
        self.readable = set()
        self.texture_desc = {}
        self.view_desc = {}
        self.created, self.views, self.parent_reads = [], [], []
        self.calls, self.instructions = [], 0
        self.device = self.object()
        self.renderer = self.alloc(0x8000)
        self.feature = self.alloc(0x2000)
        self.module = self.alloc(0x200)
        self.write(self.module+0x118, bytes([4]))  # explicit VR module fixture
        for at, value in ((0x12914d0,self.feature),(0x1291508,self.renderer),
                          (0x12915a0,self.device),(0x128c540,self.device),
                          (0x12914f8,0)):
            self.write(at,struct.pack('<Q',value))
        self.write(0x1291500,b'\x01')
        self.install_parent(1,parent)
        self.install_parent(18,shadow)
        if cache:
            wrapper=self.alloc(0x78)
            self.write(wrapper,struct.pack('<11I',*cache))
            for off in (0x30,0x38,0x40):self.write(wrapper+off,struct.pack('<Q',self.object()))
            self.write(self.feature+0x3e8,struct.pack('<Q',wrapper))
        self.uc.hook_add(self.api.UC_HOOK_MEM_READ,self.memory)
        self.uc.hook_add(self.api.UC_HOOK_CODE,self.code)
        self.image=image

    def alloc(self,n):
        p=self.next;self.next+=(n+15)//16*16
        if self.next>=self.arena+0x200000:raise ValueError('fixture heap exhausted')
        return p

    def object(self):
        p=self.alloc(16);v=self.alloc(256)
        self.write(p,struct.pack('<Q',v))
        return p

    def write(self,at,data):
        self.uc.mem_write(at,data);self.readable.update(range(at,at+len(data)))

    def read(self,at,n):return bytes(self.uc.mem_read(at,n))
    def qword(self,at):return struct.unpack('<Q',self.read(at,8))[0]
    def get(self,name):return self.uc.reg_read(getattr(self.reg,'UC_X86_REG_'+name))
    def set(self,name,value):self.uc.reg_write(getattr(self.reg,'UC_X86_REG_'+name),value)

    def install_parent(self,target,desc):
        texture=self.object();self.texture_desc[texture]=list(desc)
        # Actual VR renderer slot layout selected by the original module branch.
        base=self.renderer+0xa60+48*target
        self.write(base,struct.pack('<Q',texture))
        for off,words in ((0x18,[desc[4],4,0,desc[2],0,0]),
                          (0x10,[desc[4],4,0,0,0]),
                          (0x28,[desc[4],4,0,0,0])):
            view=self.object();self.view_desc[view]=words
            self.write(base+off,struct.pack('<Q',view))

    def memory(self,uc,access,at,n,value,data):
        if self.arena<=at<self.arena+0x200000 or self.stack<=at<self.stack+0x10000:return
        # PE code/constants are immutable evidence; mutable provider globals
        # must be explicit fixture inputs rather than accidentally zero-filled.
        if at<0x1200000:return
        if not all(x in self.readable for x in range(at,at+n)):
            raise ValueError(f'unmodeled global read {at:x} at {self.get("RIP"):x}')

    def code(self,uc,at,n,data):
        if at==self.end:uc.emu_stop();return
        if not any(a<=at<b for a,b in self.ranges):raise ValueError(f'left reviewed body at {at:x}')
        self.instructions+=1
        instruction=next(self.md.disasm(self.read(at,n),at))
        if instruction.mnemonic!='call':return
        self.calls.append(at)
        op=instruction.op_str
        if op=='0x2c0600' or op=='0x366340':return  # execute original helper body
        if op=='0x47e00':self.set('RAX',self.module)
        elif at in (0x2bfae4,0x34d208,0x3661b6,0x366403):
            obj=self.get('RCX');desc=self.texture_desc[obj]
            self.parent_reads.append(dict(callRVA=hex(at),descriptor=desc))
            self.write(self.get('RDX'),struct.pack('<11I',*desc))
        elif at in (0x2bfafa,0x2bfb10,0x2bfb1e,0x34d216,0x36652e,0x366553):
            words=self.view_desc[self.get('RCX')]
            self.write(self.get('RDX'),struct.pack('<'+'I'*len(words),*words))
        elif at in (0x2c0694,0x34d2e2,0x34d3b2,0x3665e0):
            assert self.get('RCX')==self.device and self.get('R8')==0
            words=list(struct.unpack('<11I',self.read(self.get('RDX'),44)))
            obj=self.object();self.texture_desc[obj]=words
            self.write(self.get('R9'),struct.pack('<Q',obj))
            self.created.append(dict(callRVA=hex(at),returnRVA=hex(at+n),descriptor=words,
                                     target=self.get('R13') if at==0x2c0694 else None))
            self.set('EAX',0)
        elif at in (0x2c06be,0x2c06e8,0x2c0712):
            assert self.get('RCX')==self.device
            words=list(struct.unpack('<'+'I'*(6 if at==0x2c06be else 5),
                                     self.read(self.get('R8'),24 if at==0x2c06be else 20)))
            self.views.append(dict(callRVA=hex(at),descriptor=words))
            self.write(self.get('R9'),struct.pack('<Q',self.object()));self.set('EAX',0)
        elif op in ('0x25d7c0','0x9e20'):self.set('RAX',self.alloc(self.get('RCX')))
        elif op=='0x2c0860':  # release previous slot, modeled COM lifetime only
            base=self.renderer+0xa60+48*self.get('ECX')
            self.write(base,b'\0'*48)
        elif op in ('0x2b910','0x888b0'):
            # Public view wrapper; retain descriptor for comparison. No sizing
            # takes place in these wrappers; the allocation has already issued.
            count=6 if op=='0x2b910' else 5
            self.views.append(dict(callRVA=hex(at),descriptor=list(struct.unpack('<'+'I'*count,self.read(self.get('RDX'),4*count)))))
            self.write(self.get('RCX')+(0x38 if count==6 else 0x40),struct.pack('<Q',self.object()))
        elif op in ('0x4db730','0x25dc90','0xde80'):
            pass  # debug name / heap delete only, never derive image dimensions
        else:raise ValueError(f'unmodeled call {at:x}: {op}')
        self.set('RIP',at+n)

    def run(self,role):
        self.set('RSP',self.stack+0xe000);self.set('RBP',self.stack+0xe300)
        self.set('RCX',self.feature);self.set('RDI',self.feature);self.set('RBX',self.feature)
        if role=='scene':
            begin,self.end=0x2bf950,0x2bfeb9
            self.ranges=[(begin,self.end),(0x2c0600,0x2c0852)]
        elif role=='shadow':
            begin,self.end=0x34d170,0x34d3fe
            self.ranges=[(begin,self.end)]
        elif role=='sss':
            begin,self.end=0x36612c,0x3661c8
            self.ranges=[(begin,self.end),(0x366340,0x366767)]
        else:raise ValueError(role)
        self.uc.emu_start(begin,self.end,count=50000)
        if self.get('RIP')!=self.end:raise ValueError('did not reach reviewed end')
        return dict(role=role,allocations=self.created,views=self.views,parentReads=self.parent_reads,
                    instructions=self.instructions,calls=[hex(x) for x in self.calls])


def main():
    primitives();import pefile
    assert sha(DLL)==IDENTITY
    pe=pefile.PE(str(DLL));image=pe.get_memory_mapped_image()
    # PDB GUID/age must match actual CodeView, not just a plausible symbol name.
    import uuid
    data=DLL.read_bytes();cv=data.index(b'RSDS')
    guid=str(uuid.UUID(bytes_le=data[cv+4:cv+20])).upper();age=struct.unpack_from('<I',data,cv+20)[0]
    symbols=(OUT/'provider-symbols.txt').read_text(encoding='utf-8-sig')
    assert f'pdbGuid={{{guid}}} age={age}' in symbols
    run=json.loads(RUN.read_text())['runs'][0];assert run['sampledPhasesComplete']
    rows=[json.loads(l) for l in (Path(run['path'])/'execution.jsonl').read_text().splitlines()]
    resources={r['id']:r for r in rows if r['event']=='resource'}
    slots=next(r['slots'] for r in rows if r['event']=='native_targets')
    by_target={s['target']:resources[s['resource']] for s in slots if s['kind']==0}
    desc=lambda r:[r[k] for k in ('width','height','mips','arraySize','format','samples','quality','usage','bind')]+[0,r['misc']]
    parent,shadow=desc(by_target[1]),desc(by_target[18])
    cases=[]
    for w,h in ((3647,3647),(97,53),(128,72),(129,71)):
        native,compact=[],[]
        for scale,results in ((2,native),(1,compact)):
            p=parent.copy();s=shadow.copy();p[:2]=s[:2]=[w*scale,h]
            for role in ('scene','shadow','sss'):
                result=Replay(image,p,s).run(role);results.append(result)
                assert len(result['allocations'])=={'scene':8,'shadow':2,'sss':1}[role]
                assert all(x['descriptor'][:2]==[w*scale,h] for x in result['allocations'])
                if role=='sss':
                    cached=result['allocations'][0]['descriptor']
                    assert not Replay(image,p,s,cached).run('sss')['allocations']
                    wrong=cached.copy();wrong[0]+=1
                    assert len(Replay(image,p,s,wrong).run('sss')['allocations'])==1
        for a,b in zip(native,compact):
            for x,y in zip(a['allocations'],b['allocations']):assert x['descriptor'][1:]==y['descriptor'][1:]
            assert a['views']==b['views']
        if w==3647:
            for result in native:
                for allocation in result['allocations']:
                    if allocation['target'] is not None:observed=by_target[allocation['target']]
                    else:
                        matches=[r for r in resources.values() if any(
                            f.get('module','').endswith('CommunityShaders.dll') and f.get('rva')==int(allocation['returnRVA'],16)
                            for f in r.get('creation',{}).get('stack',[]))]
                        if not matches:
                            # The optional stereo-sync copy is not referenced
                            # by this capture; its original creation block is
                            # replayed, but is not counted as a live match.
                            assert allocation['returnRVA']=='0x34d3b7'
                            allocation['observedInCapture']=False
                            continue
                        observed=matches[0]
                    assert allocation['descriptor']==observed['creation']['requestedDescriptor']
                    allocation['observedInCapture']=True
        cases.append(dict(eyeExtent=[w,h],native=native,compact=compact))
    report=dict(passed=True,providerSHA256=IDENTITY,pdbGUID=guid,pdbAge=age,
                capture=run['path'],captureSHA256=sha(Path(run['path'])/'execution.jsonl'),
                cases=cases,allocationPaths=11,liveDescriptorsMatched=10,
                changedProviderInstructions=False,changedAllocationArguments=False,
                nativeExternalCallsModeled=True,cacheReuseAndResizeChecked=True,
                wholePipelineReady=False,performanceMeasured=False)
    (OUT/'allocation-replay.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k!='cases'}))


if __name__=='__main__':main()
