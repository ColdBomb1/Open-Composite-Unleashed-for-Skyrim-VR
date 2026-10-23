"""Hash-qualified bloom UV relocation; every native filter operation is retained."""
import hashlib
import struct
from prepare_afw_native_ssr import chunks, rebuild, disassemble, instructions

ROLES = {
    '101a41414554a1bf106a7ec4d2fb7c0d6485bd269013455015afd25b994d07c1': 'bloom_vertical',
    'ca4869ffe8d269be5463fab1e994d5cb849d2b42efbf8a1f727311de204e05a2': 'bloom_horizontal',
}


def relocate(code):
    identity = hashlib.sha256(code).hexdigest()
    assert identity in ROLES
    lines = instructions(disassemble(code))
    # Both exact programs loop over c3..c17. c18 is declared but never read.
    assert 'dcl_constantbuffer CB2[19], dynamicIndexed' in lines
    assert not any('cb2[18]' in line for line in lines)
    assert sum('cb2[' in line and '+ 3]' in line for line in lines) == 2
    assert any('l(15)' in line for line in lines)
    temps = 4 if ROLES[identity] == 'bloom_vertical' else 8
    assert f'dcl_temps {temps}' in lines
    output = []
    proof = []
    expected = []
    for name, data in chunks(code):
        if name not in (b'SHDR', b'SHEX'):
            output.append((name, data))
            continue
        words = list(struct.unpack(f'<{len(data)//4}I', data))
        tokens = []; at = 2
        while at < len(words):
            size = (words[at] >> 24) & 127
            assert size and at + size <= len(words)
            tokens.append(words[at:at+size]); at += size
        assert len(tokens) == len(lines)
        patched = []
        for line, token in zip(lines, tokens):
            if line == f'dcl_temps {temps}':
                assert len(token) == 2 and token[1] == temps
                patched.append([token[0], temps+1]); expected.append(f'dcl_temps {temps+1}')
            elif line.startswith('sample_indexable') and ', t0.' in line:
                # Extended sample opcode(s), then four two-word operands:
                # destination, coordinate, texture, sampler.
                start = 1
                while token[start-1] & 0x80000000: start += 1
                assert len(token) == start + 8
                coordinate = token[start+2:start+4]
                assert (coordinate[0] >> 12) & 255 == 0  # temporary
                assert (coordinate[0] >> 20) & 3 == 1
                # mad rN.xy, coordinate, cb2[18].xyxx, cb2[18].zwzz
                mad = [(11 << 24) | 50, 0x100032, temps, *coordinate,
                       0x208046, 2, 18, 0x208ae6, 2, 18]
                # The new coordinate uses rN.xyxx. Leave resource swizzles intact.
                replacement = token[:start+2] + [0x100046, temps] + token[start+4:]
                patched.extend((mad, replacement))
                old_coord = line.split(', ')[1]
                expected.extend((f'mad r{temps}.xy, {old_coord}, cb2[18].xyxx, cb2[18].zwzz',
                                 line.replace(', '+old_coord+',', f', r{temps}.xyxx,')))
                proof.append(dict(original=line, coordinate=old_coord))
            else:
                patched.append(token); expected.append(line)
        stream = [words[0], 2+sum(map(len, patched))] + [w for t in patched for w in t]
        output.append((name, struct.pack(f'<{len(stream)}I', *stream)))
    assert len(proof) == 2
    result = rebuild(output)
    actual = instructions(disassemble(result))
    assert actual == expected, (actual, expected)
    return result, dict(originalSHA256=identity, patches=proof, nativeFilterInstructionsUnchanged=True,
                        coordinateConstants='owned CB2[18]: nativeWidth/compactWidth, 1, -eye*floor(nativeWidth/2)/compactWidth, 0')
