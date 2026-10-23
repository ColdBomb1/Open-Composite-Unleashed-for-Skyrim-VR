"""Read-only audit of the saved VR depth/world scope boundaries.

Uses the installed address library to label entries and the loaded-code capture
to verify instructions. It does not resolve external detour destinations or
establish live reachability, shader compatibility, GPU cost, or safe suppression.
"""
import argparse
import csv
import hashlib
import json
import re
from pathlib import Path

import capstone
from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_REG_RIP


def audit(capture, addresses, output, controller=None):
    code_path = capture / 'code-1000.bin'
    code = code_path.read_bytes()
    code_hash = hashlib.sha256(code).hexdigest()
    assert code_hash == '1263b629319d5dab56ed0c763084e1baf94ea206e0226f764f47e899a81229f1'
    expected = {35560: 0x5b9330, 35561: 0x5b9c00, 100411: 0x13218c0,
                100421: 0x1323250, 100422: 0x1323680, 100423: 0x1323740, 100424: 0x1323b10}
    mapped = {}
    for row in csv.reader(addresses.read_text(encoding='utf-8-sig').splitlines()):
        if len(row) == 2 and row[0].isdigit() and int(row[0]) in expected:
            mapped[int(row[0])] = int(row[1], 16)
    assert mapped == expected, mapped
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True
    ranges = {'player_view': (0x5b9330, 0x5b9bf1),
              'depth': (0x1323250, 0x1323677),
              'shadow_masks_with_existing_entry_jump': (0x1323680, 0x132373a),
              'light_projection': (0x1323740, 0x1323afc),
              'first_person': (0x13218c0, 0x1321c64),
              'water_effects': (0x5b9c00, 0x5b9e8a),
              'world': (0x1323b10, 0x1323ee0)}
    instructions = {}
    listings = {}
    for name, (start, end) in ranges.items():
        listing = list(md.disasm(code[start-0x1000:end-0x1000], start))
        assert listing and listing[-1].address + listing[-1].size == end
        instructions.update((i.address, i) for i in listing)
        listings[name] = [f'{i.address:x}: {i.mnemonic} {i.op_str}' for i in listing]

    def reference(site, target, mnemonic):
        i = instructions[site]
        assert i.mnemonic == mnemonic
        assert any(o.type == X86_OP_MEM and o.mem.base == X86_REG_RIP and
                   i.address + i.size + o.mem.disp == target for o in i.operands)
        return dict(site=hex(site), target=hex(target), instruction=f'{i.mnemonic} {i.op_str}')

    def direct_call(site, target):
        i = instructions[site]
        assert i.mnemonic == 'call' and i.operands[0].type == X86_OP_IMM
        assert i.operands[0].imm == target
        return dict(site=hex(site), target=hex(target))

    depth_accumulator = reference(0x132333e, 0x34859d8, 'mov')
    depth_dispatches = [direct_call(site, 0x12ff050) for site in (0x132340f, 0x132350c)]
    nested_light = direct_call(0x132371e, 0x1323740)
    entries = {}
    if controller:
        source = controller.read_text()
        for name, start in dict(playerBytes=0x5b9330, depthBytes=0x1323250,
                                shadowTail=0x1323686, lightBytes=0x1323740,
                                firstBytes=0x13218c0, waterBytes=0x5b9c00).items():
            match = re.search(r'const uint8_t '+name+r'\[\]=\{([^}]+)\}', source)
            assert match, name
            expected_bytes = bytes(int(v.strip(), 0) for v in match[1].split(','))
            assert code[start-0x1000:start-0x1000+len(expected_bytes)] == expected_bytes, name
            entries[name] = dict(rva=hex(start), bytes=expected_bytes.hex())
        assert code[0x1323680-0x1000] == 0xe9
        # Player's middle argument is consumed as a DWORD, so preserve EDX,
        # not only DL, even though the reference CS declaration says bool.
        for site, text in ((0x5b935c, 'movzx ebx, r8b'), (0x5b9360, 'mov r14d, edx'),
                           (0x5b9363, 'mov r13, rcx')):
            i = instructions[site]
            assert f'{i.mnemonic} {i.op_str}' == text
    stereo = [reference(site, 0x3181708, mnemonic) for site, mnemonic in
              ((0x5b936d, 'mov'), (0x13235dd, 'movzx'),
               (0x13235e8, 'mov'), (0x1323607, 'mov'),
               (0x1323cb8, 'mov'), (0x1323e15, 'mov'))]
    callsites = []
    for site, label in ((0x5b961e, 'depth (reference source label)'),
                        (0x5b9ac1, 'world (reference source label)')):
        i = instructions[site]
        assert i.mnemonic == 'call' and i.operands[0].type == X86_OP_IMM
        callsites.append(dict(site=hex(site), label=label,
                              capturedTargetRva=hex(i.operands[0].imm),
                              targetResolved=False))
    result = dict(
        readOnly=True, codeSha256=code_hash,
        addressLibrarySha256=hashlib.sha256(addresses.read_bytes()).hexdigest(),
        addressLibraryEntries={str(k): hex(v) for k, v in mapped.items()},
        ranges={k: [hex(a), hex(b)] for k, (a, b) in ranges.items()},
        depthAccumulator=depth_accumulator,
        worldAccumulatorPointerRva='0x34859e0',
        worldAccumulatorEvidence='afw_scene_boundary_audit.py',
        depthPreDispatches=depth_dispatches, stereoReferences=stereo,
        nestedLightCall=nested_light, installedEntryChecks=entries,
        controllerSha256=hashlib.sha256(controller.read_bytes()).hexdigest() if controller else None,
        patchedPlayerViewCalls=callsites,
        conclusion='Depth has a separate accumulator before the world scope. Extending only inWorld_ would not satisfy the current accumulator identity guard. Native stereo writes also occur inside these scopes.',
        nextMeasurement='Measure depth and other pre-world work at verified frame boundaries with the same frame/eye/attempt identity, while retaining existing hooks and native output. Then qualify selected-eye depth shaders and their consumers.',
        limits='Saved static capture and installed address mapping. External detour chains are unresolved here. No live depth cost, full-frame eye control, compatible Utility shader contract, or maximum savings established.')
    output.mkdir(parents=True, exist_ok=True)
    (output / 'frame-scope.json').write_text(json.dumps(result, indent=2)+'\n')
    (output / 'frame-scope.txt').write_text('\n\n'.join(
        name+'\n'+'\n'.join(rows) for name, rows in listings.items())+'\n')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('addresses', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--controller', type=Path)
    args = parser.parse_args()
    print(json.dumps(audit(args.capture, args.addresses, args.output, args.controller), indent=2))
