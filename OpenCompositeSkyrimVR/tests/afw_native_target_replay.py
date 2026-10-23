"""Replay archived native target dimension production in an isolated CPU emulator.

This executes the reviewed creation body, not the game or its external callees.
Globals are an explicit configuration model. Allocator/CS calls are intercepted
before execution, so their dimensions describe caller arguments, not GPU views.
The native configuration must match observed dimensions before a compact result
is accepted. Nothing is patched in the game, installed shaders, or shader cache.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

from afw_single_eye_domain_audit import CODE_SHA, CREATE_RVA, CREATE_END, SECTION_RVA

ROOT = Path(__file__).resolve().parents[2]
BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v125-single-eye-domain'
DEPS = BASE / 'offline-replay-deps'
CODE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v117-post-chain/engine-static/code-1000.bin'
# Reviewed call sites redirected to CS in the archived creation body. The target
# is deliberately not executed or assumed equivalent to the native allocator.
CS_COLOR = {0x1326258: 1, 0x13262c0: 4, 0x13262d3: 5, 0x132635e: 7,
            0x1326371: 13, 0x1326b16: 12}
CS_DEPTH = {0x1326970: 3, 0x1327627: 10}
NON_ALLOCATING = {0x1325d36: 0x133fa20}
CUBE_CALLS = {0x13269e2: 0, 0x1326a23: 6}
# These targets retain their native dimensions in the proposed domain policy.
# Map producer/shader qualification is still required; preserving dimensions is
# conservative and does not claim that a compact scene can already feed them.
PRESERVE_COLORS = {16: 'local map', 17: 'local map swap', 76: 'screenshot'}


def primitives():
    if DEPS.is_dir() and str(DEPS) not in sys.path:
        sys.path.insert(0, str(DEPS))
    import capstone
    import unicorn
    from unicorn import x86_const
    if unicorn.__version__ != '2.1.4':
        raise ValueError('Replay requires isolated unicorn 2.1.4')
    return capstone, unicorn, x86_const


def configuration(eye_width, eye_height, window_width=1920, window_height=1200):
    """Explicit inferred fixture inputs, not a snapshot of live engine globals."""
    return dict(eyeWidth=eye_width, eyeHeight=eye_height, windowWidth=window_width,
                windowHeight=window_height, shadowSize=2048, shadowArray=2,
                source='Modeled from V125 allocation dimensions and saved preferences; '
                       'live globals and external callees were not captured')


def replay(code, config, compact=False, preserve_independent=False):
    if hashlib.sha256(code).hexdigest() != CODE_SHA:
        raise ValueError('Unpacked native code identity mismatch')
    if not (2 <= config['eyeWidth'] <= 8192 and 2 <= config['eyeHeight'] <= 16384 and
            2 <= config['windowWidth'] <= 16384 and 2 <= config['windowHeight'] <= 16384):
        raise ValueError('Fixture must support the same-grid native stereo reference')
    capstone, uc_api, reg = primitives()
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True
    begin = CREATE_RVA + 5  # Skip the already detoured entry, not its destination.
    insns = {i.address: i for i in md.disasm(code[begin - SECTION_RVA:CREATE_END - SECTION_RVA], begin)}
    if code[0x1325d9e - SECTION_RVA:0x1325da2 - SECTION_RVA] != bytes.fromhex('448d0400'):
        raise ValueError('Packed width producer changed')
    uc = uc_api.Uc(uc_api.UC_ARCH_X86, uc_api.UC_MODE_64)
    uc.mem_map(0x1000, 0x4000000)
    uc.mem_write(SECTION_RVA, code)
    stack, size, obj = 0x10000000, 0x10000, 0x20000000
    uc.mem_map(stack, size)
    uc.mem_map(obj, 0x1000)
    uc.mem_write(obj, struct.pack('<Q', obj + 0x100))
    uc.reg_write(reg.UC_X86_REG_RSP, stack + size - 0x1000)
    initialized = set()

    def write(address, data):
        uc.mem_write(address, data)
        initialized.update(range(address, address + len(data)))

    # Values matter only in the reviewed body; unknown memory reads fail closed.
    values = {0x3186c34: config['windowWidth'], 0x3186c38: config['windowHeight'],
              0x1ed4668: 4, 0x18ff970: 16, 0x1ed46f8: 2,
              0x1ed6350: config['shadowArray'], 0x36ed2a8: config['shadowSize'],
              # Both screenshot aspect branches model the observed 160x192
              # result. This does not infer the uncaptured branch settings.
              0x1ed4680: 320, 0x1ed4698: 192, 0x1ed46b0: 320, 0x1ed46c8: 192,
              0x1ed4770: 2048, 0x1ed4788: 2048, 0x1ed47a0: 1024, 0x1ed47b8: 16}
    flags = {0x1ed46e0: 0, 0x1ed5d80: 0, 0x1ed5de0: 0, 0x1ed4740: 0,
             0x3485be5: 0, 0x1ed4728: 0, 0x1e701e0: 0, 0x1ed63d8: 0, 0x1ed5f78: 0}
    for address, value in values.items():
        write(address, struct.pack('<I', value))
    for address, value in flags.items():
        write(address, bytes([value]))
    write(0x2feb9b0, struct.pack('<Q', obj))
    write(0x15e76ac, struct.pack('<f', 0.75))
    rows, skipped, visited = [], [], []

    def on_memory(_uc, access, address, length, value, _data):
        if stack <= address and address + length <= stack + size or obj <= address and address + length <= obj + 0x1000:
            return
        if access == uc_api.UC_MEM_WRITE:
            if address < 0x1800000:
                raise ValueError('Creation tried to write code/read-only data')
            initialized.update(range(address, address + length))
        elif not all(p in initialized for p in range(address, address + length)):
            raise ValueError(f'Unmodeled global read at {address:x}, RIP={uc.reg_read(reg.UC_X86_REG_RIP):x}')

    def on_code(_uc, address, length, _data):
        if address not in insns:
            raise ValueError(f'Execution left reviewed creation body at {address:x}')
        i = insns[address]
        visited.append(address)
        if compact and address == 0x1325d9e:
            # Counterfactual register result of mov r8d,eax instead of 2*eax.
            # This changes only isolated emulator state, not archived bytes.
            uc.reg_write(reg.UC_X86_REG_R8, uc.reg_read(reg.UC_X86_REG_EAX))
            uc.reg_write(reg.UC_X86_REG_RIP, address + length)
        elif i.mnemonic == 'ret':
            uc.emu_stop()
        elif i.mnemonic == 'call':
            if address == 0x1325d6b:
                write(uc.reg_read(reg.UC_X86_REG_RDX), struct.pack('<I', config['eyeWidth']))
                write(uc.reg_read(reg.UC_X86_REG_R8), struct.pack('<I', config['eyeHeight']))
            elif address in NON_ALLOCATING:
                if i.op_str != hex(NON_ALLOCATING[address]):
                    raise ValueError('Initializer call identity changed')
                skipped.append(dict(callRVA=hex(address), role='name initializer, not executed'))
            elif address in CUBE_CALLS:
                if uc.reg_read(reg.UC_X86_REG_EDX) != CUBE_CALLS[address]:
                    raise ValueError('Cube call arguments changed')
                skipped.append(dict(callRVA=hex(address), role='cube allocator, not executed'))
            else:
                target = i.operands[0].imm if i.operands[0].type == capstone.CS_OP_IMM else None
                kind = (0 if target == 0xdc7980 or address in CS_COLOR else
                        1 if target == 0xdc79d0 or address in CS_DEPTH else None)
                if kind is None:
                    raise ValueError(f'Unreviewed callee at {address:x}: {i.op_str}')
                index, pointer = uc.reg_read(reg.UC_X86_REG_EDX), uc.reg_read(reg.UC_X86_REG_R8)
                if address in CS_COLOR and index != CS_COLOR[address] or address in CS_DEPTH and index != CS_DEPTH[address]:
                    raise ValueError('CS call identity mismatch')
                props = bytes(uc.mem_read(pointer, 40 if kind == 0 else 28))
                width, height = struct.unpack_from('<II', props)
                row = dict(kind=kind, id=index, callRVA=hex(address), returnRVA=hex(address + length),
                           width=width, height=height, props=props.hex(),
                           externalShim=address in CS_COLOR or address in CS_DEPTH)
                if kind == 0:
                    row['mipLevel'], row['aliasTarget'] = struct.unpack_from('<iI', props, 16)
                if compact and preserve_independent and kind == 0 and index in PRESERVE_COLORS:
                    row['uncorrectedDimensions'] = [width, height]
                    row['width'] = config['eyeWidth']
                    row['height'] = config['eyeHeight'] // 2 if index in (16, 17) else config['eyeHeight']
                    row['preserveReason'] = PRESERVE_COLORS[index]
                    patched = bytearray(props)
                    struct.pack_into('<II', patched, 0, row['width'], row['height'])
                    row['props'] = patched.hex()  # Modeled caller override, never written to game.
                rows.append(row)
            # Caller ignores callee return values. No callee body or D3D work is
            # executed, and no volatile-register preservation claim is made.
            uc.reg_write(reg.UC_X86_REG_RIP, address + length)

    uc.hook_add(uc_api.UC_HOOK_MEM_READ | uc_api.UC_HOOK_MEM_WRITE, on_memory)
    uc.hook_add(uc_api.UC_HOOK_CODE, on_code)
    uc.emu_start(begin, CREATE_END, count=100000)
    if not visited or visited[-1] != CREATE_END - 1:
        raise ValueError('Creation replay did not reach return')
    return dict(targets=rows, skipped=skipped, instructionsExecuted=len(visited),
                compactProducer=compact, preserveIndependent=preserve_independent,
                configuration=config, modeledGlobals={hex(a): v for a, v in values.items()},
                modeledFlags={hex(a): v for a, v in flags.items()}, modeledAspectThreshold=0.75,
                emulated=True, gameMutated=False, calleeBodiesExecuted=False)


def compare(native, observed, generation=1):
    actual = [r for r in observed['records'] if r['generation'] == generation]
    if not actual:
        raise ValueError('Requested observed generation is absent')
    generated = {(r['kind'], r['id']): r for r in native['targets']}
    mismatches, matched, excluded = [], [], []
    for row in actual:
        key = row['kind'], row['id']
        r = generated.pop(key, None)
        if r is None:
            excluded.append(dict(kind=key[0], id=key[1], reason='not produced by replayed direct color/depth calls'))
        elif r['externalShim'] or key == (0, 75):
            excluded.append(dict(kind=key[0], id=key[1],
                                 reason=('external CS shim not executed' if r['externalShim'] else
                                         'independent screenshot preset globals not captured; dimensions changed between startup generations'),
                                 nativeCallerDimensions=[r['width'], r['height']],
                                 observedWorkerDimensions=[row['requestedWidth'], row['requestedHeight']]))
        elif [r['width'], r['height']] != [row['requestedWidth'], row['requestedHeight']]:
            mismatches.append(dict(kind=key[0], id=key[1], replay=[r['width'], r['height']],
                                   observed=[row['requestedWidth'], row['requestedHeight']]))
        else:
            matched.append(dict(kind=key[0], id=key[1], dimensions=[r['width'], r['height']]))
    for r in generated.values():
        mismatches.append(dict(kind=r['kind'], id=r['id'], reason='native caller produced unobserved target'))
    return dict(complete=not mismatches, matched=matched, excluded=excluded, mismatches=mismatches,
                comparison='width/height only; no views, opaque padding, CS output behavior or GPU-time claim')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('observed', type=Path)
    ap.add_argument('output', type=Path)
    args = ap.parse_args()
    observed = json.loads(args.observed.read_text(encoding='utf-8-sig'))
    if not observed['complete']:
        raise ValueError('Unqualified allocation observations')
    grid = observed['mainGenerations'][0]
    config = configuration(grid['eyeWidth'], grid['eyeHeight'])
    code = CODE.read_bytes()
    native = replay(code, config)
    qualification = compare(native, observed)
    raw_compact = replay(code, config, True)
    proposed = replay(code, config, True, True)
    native_map = {(r['kind'], r['id']): r for r in native['targets']}
    changed = [dict(kind=r['kind'], id=r['id'], before=[native_map[r['kind'], r['id']]['width'], native_map[r['kind'], r['id']]['height']],
                    after=[r['width'], r['height']], preserveReason=r.get('preserveReason'))
               for r in proposed['targets'] if (r['width'], r['height']) !=
               (native_map[r['kind'], r['id']]['width'], native_map[r['kind'], r['id']]['height'])]
    result = dict(version='native target dimension replay', baselineQualification=qualification,
                  native=native, uncorrectedCompact=raw_compact, proposedCompact=proposed, changed=changed,
                  deployed=False, runtimeReady=False, performanceSavingsMeasured=False,
                  limits='CPU execution of archived caller body with explicit modeled globals. External CS, cube, '
                         'initializer and allocator bodies are not executed. No actual compact GPU allocations or '
                         'views, shader completeness, camera/history ownership, UI or submission qualification.')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(complete=qualification['complete'], matched=len(qualification['matched']),
                         excluded=len(qualification['excluded']), mismatches=qualification['mismatches'],
                         proposedDimensionChanges=len(changed), runtimeReady=False)))
    return 0 if qualification['complete'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
