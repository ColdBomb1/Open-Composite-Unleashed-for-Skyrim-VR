"""Join native copyable-target allocation, issued copies and desktop HDR code.

Original engine instructions execute only in the isolated emulator. Descriptor
production and public calls are modeled; no running game or provider is patched.
"""
from pathlib import Path
import json
import struct
from afw_native_target_replay import primitives, CODE, CODE_SHA, SECTION_RVA
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v151-cache-boundaries'
CAPTURE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v150-native-execution/runtime/79948-1715674250/execution.jsonl'


def replay(target, descriptor):
    cs,api,reg=primitives();code=CODE.read_bytes();assert sha(CODE)==CODE_SHA
    uc=api.Uc(api.UC_ARCH_X86,api.UC_MODE_64)
    uc.mem_map(SECTION_RVA,(len(code)+4095)//4096*4096);uc.mem_write(SECTION_RVA,code)
    uc.mem_map(0x3000000,0x1000000)
    arena,stack=0x10000000,0x20000000
    uc.mem_map(arena,0x10000);uc.mem_map(stack,0x10000)
    renderer,props,device,table=arena,arena+0x5000,arena+0x6000,arena+0x6100
    uc.mem_write(0x317e798,struct.pack('<Q',device))
    uc.mem_write(device,struct.pack('<Q',table))
    p=bytearray(40);struct.pack_into('<III',p,0,descriptor[0],descriptor[1],descriptor[4])
    p[12]=1;p[13]=int(bool(descriptor[8]&128));p[14]=int(descriptor[2]==0)
    struct.pack_into('<I',p,16,0xffffffff)
    uc.mem_write(props,bytes(p))
    for name,value in [('RCX',renderer),('RDX',target),('R9',props),('RSP',stack+0xf000)]:
        uc.reg_write(getattr(reg,'UC_X86_REG_'+name),value)
    allocations=[];views=[];md=cs.Cs(cs.CS_ARCH_X86,cs.CS_MODE_64)
    def get(name):return uc.reg_read(getattr(reg,'UC_X86_REG_'+name))
    def on_code(_uc,at,size,_data):
        assert 0xdbc440<=at<=0xdbc5ed
        i=next(md.disasm(bytes(uc.mem_read(at,size)),at))
        if i.mnemonic=='ret':uc.emu_stop();return
        if i.mnemonic!='call':return
        assert get('RCX')==device
        if at in (0xdbc4f6,0xdbc55a):
            desc=list(struct.unpack('<11I',bytes(uc.mem_read(get('RDX'),44))))
            obj=arena+0x7000+len(allocations)*0x100
            allocations.append(dict(callRVA=hex(at),returnRVA=hex(at+size),descriptor=desc,slotOffset=get('R9')-renderer))
            assert get('R8')==0
        else:
            assert at in (0xdbc514,0xdbc532,0xdbc581,0xdbc5c8)
            obj=arena+0x8000+len(views)*0x100
            views.append(dict(callRVA=hex(at),texture=get('RDX'),slotOffset=get('R9')-renderer))
        uc.mem_write(get('R9'),struct.pack('<Q',obj));uc.reg_write(reg.UC_X86_REG_RAX,0)
        uc.reg_write(reg.UC_X86_REG_RIP,at+size)
    uc.hook_add(api.UC_HOOK_CODE,on_code)
    uc.emu_start(0xdbc440,0xdbc5ee,count=1000)
    assert get('RIP')==0xdbc5ed and len(allocations)==2
    assert allocations[0]['slotOffset']==0xa60+target*48
    assert allocations[1]['slotOffset']==0xa68+target*48
    assert any(v['slotOffset']==0xa80+target*48 for v in views)
    return dict(allocations=allocations,views=views)


def main():
    rows=[json.loads(s) for s in CAPTURE.read_text().splitlines()]
    assert rows[-1]['reason']=='complete' and not rows[-1]['failed']
    resources={r['id']:r for r in rows if r['event']=='resource'}
    slots=next(r['slots'] for r in rows if r['event']=='native_targets')
    colors={s['target']:s['resource'] for s in slots if s['kind']==0}
    closed={(r['phase'],r['frame']) for r in rows if r['event']=='frame_end'}
    cases=[]
    for target in (1,12):
        parent=resources[colors[target]]
        copies=[r for r in rows if r['event']=='resource_operation' and r['operation']=='CopyResource' and
                r['source']==parent['id'] and (r['phase'],r['frame']) in closed and resources[r['destination']].get('bind')==8]
        destinations={r['destination'] for r in copies};assert len(destinations)==1
        child=resources[destinations.pop()];origin=child['creation']
        assert origin['available'] and not origin['initialData']
        assert any(Path(f.get('module','')).name=='SkyrimVR.exe' and f.get('rva')==0xdbc55d for f in origin['stack'])
        native=parent['creation']['requestedDescriptor'];runs=[]
        for ew,eh in [(3647,3647),(97,53),(128,72),(129,71)]:
            # The underwater mask is rounded after deriving its half-resolution
            # chain from the single image root, never ceil(native width / 2).
            pair={}
            for name,slots_count in [('native',2),('compact',1)]:
                desc=native.copy();desc[:2]=[ew*slots_count,eh] if target==1 else [ew*slots_count//2,eh//2]
                pair[name]=replay(target,desc)
                assert pair[name]['allocations'][0]['descriptor']==desc
                expected=desc.copy();expected[8]=8
                assert pair[name]['allocations'][1]['descriptor']==expected
            if ew==3647:assert pair['native']['allocations'][1]['descriptor']==origin['requestedDescriptor']
            runs.append(dict(eyeExtent=[ew,eh],**pair))
        cases.append(dict(target=target,parent=parent['id'],copy=child['id'],issuedCopies=len(copies),
                          parentSlot=0xa60+target*48,copySlot=0xa68+target*48,copySRVSlot=0xa80+target*48,runs=runs))
    known=json.loads((CAPTURE.parents[2]/'known-programs.json').read_text())['bytecodeFiles']
    dxgi=Path('C:/Windows/System32/dxgi.dll');binary=dxgi.read_bytes();matches=[]
    for h in ['1b41795f890abbf3ea47aaf6721f09b4479178547136b4a277ae206e00a5a4d9','9b308968c6040bf34c446d1462010b8d76c8af39305b762519aa26e314cc7ee0']:
        path=Path(known[h]);assert sha(path)==h;data=path.read_bytes();offset=binary.find(data);assert offset>=0
        matches.append(dict(sha256=h,bytecodeFile=str(path),moduleFileOffset=offset,bytes=len(data)))
    report=dict(passed=True,capture=str(CAPTURE),captureSHA256=sha(CAPTURE),engineCode=str(CODE),engineCodeSHA256=CODE_SHA,
        nativeCopies=cases,desktopHDR=dict(module=str(dxgi),sha256=sha(dxgi),exactCodeMatches=matches),
        modeledCalls=True,wholePipelineReady=False,performanceMeasured=False)
    (BASE/'copy-targets.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(dict(passed=True,targets=len(cases),grids=4,desktopProgramsMatched=2)))


if __name__=='__main__':main()
