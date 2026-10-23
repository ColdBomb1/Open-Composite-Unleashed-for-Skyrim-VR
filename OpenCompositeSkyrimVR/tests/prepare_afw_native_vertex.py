"""Create hash-bound single-eye VS variants without recompiling vertex math.

The only changed instruction writes the already-qualified physical-eye index.
All resource declarations, arithmetic, clip/cull outputs, and other DXBC chunks
remain native. This offline experiment is not a generic runtime shader patcher.
"""
import hashlib
import re
import struct

from prepare_afw_native_ssr import chunks, container_hash, disassemble, instructions, rebuild


def tokens(data):
    words = list(struct.unpack(f'<{len(data)//4}I', data))
    if words[1] != len(words) or (words[0] >> 16) != 1:
        raise ValueError('expected vertex shader token stream')
    result = []
    at = 2
    while at < len(words):
        count = words[at+1] if (words[at] & 0x7ff) == 53 else (words[at] >> 24) & 127
        if not count or at + count > len(words):
            raise ValueError('invalid instruction length')
        result.append(words[at:at+count])
        at += count
    return words[:2], result


def prepare_eye(code, expected_sha, eye):
    if eye not in (0, 1) or hashlib.sha256(code).hexdigest() != expected_sha:
        raise ValueError('native identity or physical eye mismatch')
    if container_hash(code[20:]) != code[4:20]:
        raise ValueError('invalid DXBC checksum')
    lines = instructions(disassemble(code))
    instance = [re.fullmatch(r'dcl_input_sgv (v\d+)\.x, instance_id', s) for s in lines]
    instance = [m[1] for m in instance if m]
    if len(instance) != 1:
        raise ValueError('one native instance-id input required')
    reads = [(i, s) for i, s in enumerate(lines) if re.search(r'\b' + instance[0] + r'\.', s)]
    if len(reads) != 2:
        raise ValueError('instance-id has uses beyond eye selection')
    start, line = reads[1]
    parity = re.fullmatch(r'and(?: \[precise\([xyzw]+\)\])? (r\d+\.[xyzw]), ' + instance[0] + r'\.x, l\(1\)', line)
    if not parity:
        raise ValueError('unrecognized eye parity')
    reg = parity[1]
    normalized = [re.sub(r' \[precise(?:\([xyzw]+\))?\]', '', s) for s in lines]
    if normalized[start+1:start+4] != [f'utof {reg}, {reg}', f'mul {reg}, {reg}, cb13[0].y', f'ftou {reg}, {reg}']:
        raise ValueError('unrecognized stereo eye conversion')
    index = start + 3
    selection = re.fullmatch(r'movc ' + re.escape(reg) + r', r\d+\.[xyzw], cb[79]\[0\]\.z, ' + re.escape(reg), normalized[index+1])
    if selection:
        index += 1
    elif any(re.search(r'cb[79]\[0\]\.z', s) for s in normalized):
        raise ValueError('unrecognized later eye override')
    parts = chunks(code)
    if sum(name in (b'SHDR', b'SHEX') for name, _ in parts) != 1:
        raise ValueError('one shader stream required')
    output = []
    for name, data in parts:
        if name not in (b'SHDR', b'SHEX'):
            output.append((name, data))
            continue
        header, stream = tokens(data)
        if len(stream) != len(lines):
            raise ValueError('disassembly/token alignment')
        old = stream[index]
        # Scalar temporary destination with one immediate register index.
        if (old[1] >> 12) & 255 or (old[1] >> 20) & 3 != 1 or old[1] & 0x80000000:
            raise ValueError('unsupported eye destination')
        stream[index] = [(5 << 24) | (old[0] & 0x007ff800) | 54, old[1], old[2], 0x4001, eye]
        flat = [word for ins in stream for word in ins]
        output.append((name, struct.pack(f'<{len(flat)+2}I', header[0], len(flat)+2, *flat)))
    result = rebuild(output)
    after = instructions(disassemble(result))
    if len(after) != len(lines) or any(a != b for i, (a, b) in enumerate(zip(lines, after)) if i != index):
        raise ValueError('unintended instruction changes')
    if not re.fullmatch(r'mov(?: \[precise\([xyzw]+\)\])? ' + re.escape(reg) + r', l\(' + str(eye) + r'\)', after[index]):
        raise ValueError('physical-eye instruction verification')
    return result, dict(instruction=index, before=lines[index], after=after[index],
                        instructions=len(lines), changedInstructions=1,
                        otherChunksIdentical=True, instanceInputOnlySelectsEye=True)
