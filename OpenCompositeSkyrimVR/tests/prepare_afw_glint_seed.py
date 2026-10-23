"""Extract the original executed glint seed arithmetic, without recompiling it."""
import hashlib
import re
import struct
from prepare_afw_native_ssr import chunks, disassemble, instructions, rebuild


def extract(code):
    lines = instructions(disassemble(code))
    starts = [i for i, s in enumerate(lines) if re.match(r'imad (r\d+)\.([xyzw]{2}), (r\d+)\.([xyzw]+), ', s)
              and s.count('0x0019660d') == 2 and s.count('0x3c6ef35f') == 2]
    if len(starts) != 1:
        raise ValueError('glint seed shape is not unique')
    start = starts[0]
    coordinate = re.match(r'imad (r\d+)\.([xyzw]{2}), (r\d+)\.([xyzw]+), ', lines[start])
    end = next(i for i in range(start, min(start + 20, len(lines)))
               if re.fullmatch(r'frc (r\d+)\.([xyzw]), \1\.\2', lines[i]))
    output = re.fullmatch(r'frc (r\d+)\.([xyzw]), \1\.\2', lines[end])
    seed = lines[start:end + 1]
    expected = ('imad', 'imad', 'imad', 'ushr', 'xor', 'imad', 'ushr', 'xor', 'utof', 'mul', 'mad', 'frc')
    if tuple(s.split()[0] for s in seed) != expected:
        raise ValueError('glint hash instructions changed')
    # Follow only the straight-line coordinate and frame-count dependencies.
    # Do not copy or guess results from intervening material branches/textures.
    selected = set(range(start, end + 1))
    visited = set()
    pattern = re.compile(r'^(\w+) (r\d+)\.([xyzw]+),')
    allowed = {'mov', 'add', 'mul', 'mad', 'ftou', 'utof'}

    def need(reg, component, before):
        key = reg, component, before
        if key in visited:return
        visited.add(key)
        for i in range(before - 1, -1, -1):
            m = pattern.match(lines[i])
            if not m or m[2] != reg or component not in m[3]:
                continue
            if m[1] not in allowed:
                raise ValueError('nontrivial glint seed dependency: ' + lines[i])
            selected.add(i)
            lane = 'xyzw'.index(component)
            for source, swizzle in re.findall(r'\b(r\d+)\.([xyzw]+)', lines[i].split(',', 1)[1]):
                need(source, swizzle[0] if len(swizzle) == 1 else swizzle[lane], i)
            return
        raise ValueError('missing glint seed dependency: ' + reg + '.' + component)

    for component in coordinate[2]:
        swizzle = coordinate[4]
        source_component = swizzle[0] if len(swizzle) == 1 else swizzle['xyzw'.index(component)]
        need(coordinate[3], source_component, start)
    frame = re.fullmatch(r'mul r\d+\.[xyzw], (r\d+)\.([xyzw]), l\(0.381966\)', seed[-3])
    if not frame:
        raise ValueError('glint frame-count shape changed')
    need(frame[1], frame[2], start)
    chosen = sorted(selected)
    if any(lines[i].startswith(('if_', 'else', 'endif', 'loop', 'ret', 'discard', 'sample', 'ld')) for i in chosen):
        raise ValueError('unexpected material work in glint seed')
    depth = 0
    for i, line in enumerate(lines[:end+1]):
        op = line.split()[0]
        if op in ('endif', 'endloop', 'endswitch'):depth -= 1
        if i in selected and depth:
            raise ValueError('conditional glint seed dependency')
        if op.startswith('if_') or op in ('loop', 'switch'):depth += 1
    parts = []
    for name, data in chunks(code):
        if name == b'OSGN':
            data = struct.pack('<I', 1) + data[4:]
        if name not in (b'SHDR', b'SHEX'):
            parts.append((name, data)); continue
        words = list(struct.unpack(f'<{len(data)//4}I', data)); stream = []; at = 2
        while at < len(words):
            n = words[at + 1] if words[at] & 0x7ff == 53 else (words[at] >> 24) & 127
            assert n and at + n <= len(words)
            stream.append(words[at:at+n]); at += n
        assert len(stream) == len(lines)
        declarations = [i for i, s in enumerate(lines) if s.startswith('dcl_') and
                        not s.startswith(('dcl_sampler ', 'dcl_resource_', 'dcl_output o1', 'dcl_output o2',
                                          'dcl_output o3', 'dcl_output o4', 'dcl_output o5', 'dcl_output o6', 'dcl_output o7'))]
        body = [w for i in declarations + chosen for w in stream[i]]
        # Output the extracted scalar seed to every channel of target 0.
        component = 'xyzw'.index(output[2])
        source = 2 | (1 << 2) | (sum(component << (2*k) for k in range(4)) << 4) | (1 << 20)
        body += [(5 << 24) | 54, 0x1020f2, 0, source, int(output[1][1:]), (1 << 24) | 62]
        parts.append((name, struct.pack(f'<{len(body)+2}I', words[0], len(body)+2, *body)))
    result = rebuild(parts)
    after = instructions(disassemble(result))
    assert [lines[i] for i in chosen] == after[len(declarations):-2]
    return result, dict(sourceSHA256=hashlib.sha256(code).hexdigest(), seedInstructions=[lines[i] for i in chosen],
                        originalInstructionIndices=chosen, noShaderRecompilation=True,
                        omittedMaterialInstructions=True, seedRegister=output[1] + '.' + output[2])
