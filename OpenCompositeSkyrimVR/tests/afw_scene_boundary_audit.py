"""Verify the saved loaded-code evidence for the V46 scene controller (offline)."""
import hashlib
import json
import struct
from pathlib import Path
import capstone
import pefile


def audit(exe, capture, output):
    exe_hash = hashlib.sha256(exe.read_bytes()).hexdigest()
    assert exe_hash == '6961efb4f4775a307b0fc9a3d637542c1e090be207d3b09467eab216b7f87971'
    code = (capture / 'code-1000.bin').read_bytes()
    assert hashlib.sha256(code).hexdigest() == '1263b629319d5dab56ed0c763084e1baf94ea206e0226f764f47e899a81229f1'
    pe = pefile.PE(str(exe))
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    ranges = {
        'accumulator_constructor': (0x1308080, 0x13080b3),
        'world_accumulator_owner': (0x5b44c0, 0x5b4513),
        'pre_dispatch_camera_then_slot_2a': (0x12ff050, 0x12ff0d2),
        'post_dispatch_slot_2b': (0x12ff0e0, 0x12ff0f0),
        'pre_and_post_entries': (0x13092f0, 0x13093a0),
        'world': (0x1323b10, 0x1323ee0),
        'native_layout_selection': (0xdc3349, 0xdc348c),
        'object_instanced_helper': (0xdbdf60, 0xdbe0b4),
    }
    table = {hex(slot): struct.unpack('<Q', pe.get_data(0x18fd880+8*slot, 8))[0]-pe.OPTIONAL_HEADER.ImageBase
             for slot in (0x2a, 0x2b)}
    assert table == {'0x2a': 0x13092f0, '0x2b': 0x1309360}
    rows = {}
    for name, (start, end) in ranges.items():
        rows[name] = [f'{a:x}: {m} {o}' for a, n, m, o in md.disasm_lite(code[start-0x1000:end-0x1000], start)]
    output.mkdir(parents=True, exist_ok=True)
    (output/'boundaries.txt').write_text('\n\n'.join(k+'\n'+'\n'.join(v) for k, v in rows.items())+'\n')
    result = dict(exeSha256=exe_hash, capture=str(capture), vtableRva='0x18fd880', slots=table,
                  worldAccumulatorPointerRva='0x34859e0', nativeStereoRva='0x3181708',
                  cameraSlotsModified=False, layoutDirtyBit='0x400',
                  correction='Post-resolve alone excludes the opaque pre-resolve groups. dbdf60 is the object-instanced entry; dbdf90 is internal.',
                  limits='Saved static code, not proof of current live reachability, total frame coverage, visual correctness or savings. Runtime checks entry bytes/vtable and publishes phase coverage.')
    (output/'audit.json').write_text(json.dumps(result, indent=2)+'\n')
    return result


if __name__ == '__main__':
    import argparse
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('exe', type=Path);p.add_argument('capture', type=Path);p.add_argument('output', type=Path)
    a=p.parse_args();print(json.dumps(audit(a.exe,a.capture,a.output),indent=2))
