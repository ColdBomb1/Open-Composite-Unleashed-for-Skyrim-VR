"""Verify the saved native depth accumulator and instance-count ordering."""
import argparse
import hashlib
import json
from pathlib import Path
import capstone


def audit(capture, output):
    code=capture.read_bytes()
    digest=hashlib.sha256(code).hexdigest()
    assert digest=='1263b629319d5dab56ed0c763084e1baf94ea206e0226f764f47e899a81229f1'
    decoder=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_64)
    decoder.detail=True
    ranges={'depth':(0x1323250,0x1323677),'dispatch':(0x12ff050,0x12ff0d2),
            'object_helper':(0xdbdf60,0xdbe0b4)}
    decoded={name:list(decoder.disasm(code[a-4096:b-4096],a)) for name,(a,b) in ranges.items()}
    ins={i.address:i for rows in decoded.values() for i in rows}
    ref=ins[0x132333e];mem=ref.operands[1].mem
    assert ref.mnemonic=='mov' and ref.reg_name(ref.operands[0].reg)=='rsi'
    assert ref.reg_name(mem.base)=='rip' and ref.address+ref.size+mem.disp==0x34859d8
    assert ins[0x13233ff].op_str=='r8d, 0x21' and ins[0x1323405].op_str=='rdx, rsi'
    assert ins[0x132340f].mnemonic=='call' and ins[0x132340f].operands[0].imm==0x12ff050
    assert ins[0x12ff0bc].op_str=='qword ptr [rax + 0x150]'
    assert ins[0xdbdfc5].mnemonic=='call' and ins[0xdbdfc5].operands[0].imm==0xdc2e70
    assert ins[0xdbe068].op_str=='byte ptr [r14 + 8], bl'
    assert ins[0xdbe075].op_str=='r8d, [rax + rax]'
    assert ins[0xdbe07b].op_str=='r8d, dword ptr [rsp + 0x80]'
    assert ins[0xdbe09b].op_str=='qword ptr [rax + 0xa0]'
    output.mkdir(parents=True,exist_ok=True)
    (output/'depth-native-audit.txt').write_text('\n\n'.join(name+'\n'+'\n'.join(f'{i.address:x}: {i.mnemonic} {i.op_str}' for i in rows) for name,rows in decoded.items()))
    result=dict(capture=str(capture.resolve()),sha256=digest,depthAccumulator='0x34859d8',flags='0x21',
                dispatchSlot='0x2a',objectHelper='0xdbdf60',flushBeforeInstanceCount=True,
                limitations='Saved native code evidence; not current live reachability or proof of shader/consumer correctness. Live D3D index/instance receipts must confirm work removal.')
    (output/'depth-native-audit.json').write_text(json.dumps(result,indent=2)+'\n')
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('capture',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();print(json.dumps(audit(a.capture,a.output),indent=2))
