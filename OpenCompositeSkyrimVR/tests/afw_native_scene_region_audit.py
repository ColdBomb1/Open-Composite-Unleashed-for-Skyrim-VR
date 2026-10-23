"""Audit native stereo save/restore callees inside the saved scene accumulators."""
import argparse
import hashlib
import json
from pathlib import Path
import capstone


def audit(capture, output):
    code=capture.read_bytes()
    digest=hashlib.sha256(code).hexdigest()
    assert digest=='1263b629319d5dab56ed0c763084e1baf94ea206e0226f764f47e899a81229f1'
    md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_64)
    md.detail=True
    ranges={
        'pre_call':(0x13093a0,0x13099c0),
        'post_call':(0x13099c0,0x130a220),
        'native_pre':(0x1324000,0x13244c8),
        'native_post':(0x1332360,0x1332742),
    }
    decoded={k:list(md.disasm(code[a-0x1000:b-0x1000],a)) for k,(a,b) in ranges.items()}
    by_address={i.address:i for rows in decoded.values() for i in rows}
    for caller,target in ((0x130991f,0x1324000),(0x1309b83,0x1332360)):
        ins=by_address[caller]
        assert ins.mnemonic=='call' and ins.operands[0].imm==target
    accesses=[]
    for addr,op,reg in ((0x132403b,'movzx','edi'),(0x1324046,'mov',None),(0x132448b,'mov','dil'),
                        (0x133238e,'movzx','ebp'),(0x1332399,'mov',None),(0x133271a,'mov','bpl')):
        ins=by_address[addr]
        assert ins.mnemonic==op
        memory=next(x for x in ins.operands if x.type==capstone.CS_OP_MEM)
        assert ins.reg_name(memory.mem.base)=='rip' and ins.address+ins.size+memory.mem.disp==0x3181708
        if reg:assert reg in ins.op_str
        else:assert ins.operands[1].type==capstone.CS_OP_IMM and ins.operands[1].imm==0
        accesses.append(dict(rva=hex(addr),instruction=f'{ins.mnemonic} {ins.op_str}'))
    assert by_address[0x1332385].op_str=='r14d, r8d'
    assert by_address[0x1332388].op_str=='rsi, edx'
    assert by_address[0x133238b].op_str=='rdi, rcx'
    assert by_address[0x1332721].op_str=='eax, esi'
    output.mkdir(parents=True,exist_ok=True)
    (output/'native-regions.txt').write_text('\n\n'.join(k+'\n'+'\n'.join(f'{i.address:x}: {i.mnemonic} {i.op_str}' for i in rows) for k,rows in decoded.items())+'\n')
    result=dict(loadedCodeSha256=digest,stereoFlagRva='0x3181708',accesses=accesses,
                pre=dict(caller='0x130991f',entry='0x1324000',signature='void()'),
                post=dict(caller='0x1309b83',entry='0x1332360',signature='uint32_t(void*, int32_t, uint32_t)'),
                limits='Saved loaded code establishes the save/clear/restore pattern and scene call sites. Does not establish live AFW lease ownership at entry, or explain all V48 performance loss; runtime receipts must measure those.')
    (output/'native-regions.json').write_text(json.dumps(result,indent=2)+'\n')
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('capture',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();print(json.dumps(audit(a.capture,a.output),indent=2))
