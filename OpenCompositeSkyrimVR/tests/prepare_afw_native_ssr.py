"""Prepare exact-identity native SSR variants, preserving its raymarch program.

No runtime code scanning or provider ABI. Only image packing and the immutable
physical-eye selector change. Original instructions and declarations otherwise
remain intact. Variants still require pixel qualification before runtime use.
"""
import ctypes as C
import hashlib
import json
import math
import struct
from pathlib import Path
from verify_afw_compact_boundaries import ROOT, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v151-cache-boundaries'
IDENTITY = 'fa0203615c6d61efb4395b6163fbfc36ce3c901d35569eb6cb18d916a9037fe6'


def container_hash(data):
    # MD5 compression with the DXBC retail final-block layout documented by
    # Microsoft's open source implementation (not a security/authenticity hash):
    # https://github.com/microsoft/DirectXShaderCompiler/blob/main/lib/DxilHash/DxilHash.cpp
    n = len(data)
    rest = n % 64
    prefix, tail = data[:n-rest] if rest else data, data[n-rest:] if rest else b''
    if rest < 56:
        final = struct.pack('<I', n*8) + tail + b'\x80' + bytes(55-rest) + struct.pack('<I', (n*2)|1)
    else:
        final = tail + b'\x80' + bytes(63-rest) + struct.pack('<I', n*8) + bytes(56) + struct.pack('<I', (n*2)|1)
    state = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476]
    shifts = [7,12,17,22]*4 + [5,9,14,20]*4 + [4,11,16,23]*4 + [6,10,15,21]*4
    constants = [int(abs(math.sin(i+1))*(1 << 32)) & 0xffffffff for i in range(64)]
    for at in range(0, len(prefix+final), 64):
        words = struct.unpack_from('<16I', prefix+final, at)
        a,b,c,d = state
        for i in range(64):
            if i < 16: f,g = (b&c)|(~b&d), i
            elif i < 32: f,g = (d&b)|(~d&c), (5*i+1)%16
            elif i < 48: f,g = b^c^d, (3*i+5)%16
            else: f,g = c^(b|~d), (7*i)%16
            x = (a+f+constants[i]+words[g]) & 0xffffffff
            s = shifts[i]
            a,b,c,d = d,(b+((x<<s)|(x>>(32-s)))) & 0xffffffff,b,c
        state = [(x+y)&0xffffffff for x,y in zip(state,(a,b,c,d))]
    return struct.pack('<4I', *state)


def disassemble(code):
    f = C.WinDLL('d3dcompiler_47.dll').D3DDisassemble
    f.argtypes = [C.c_void_p,C.c_size_t,C.c_uint,C.c_char_p,C.POINTER(C.c_void_p)]
    f.restype = C.c_long
    blob = C.c_void_p()
    if f(code,len(code),0,None,C.byref(blob)) < 0: raise ValueError('D3DDisassemble')
    table = C.cast(blob,C.POINTER(C.POINTER(C.c_void_p))).contents
    try:
        p = C.WINFUNCTYPE(C.c_void_p,C.c_void_p)(table[3])(blob)
        n = C.WINFUNCTYPE(C.c_size_t,C.c_void_p)(table[4])(blob)
        return C.string_at(p,n).decode().rstrip('\0')
    finally: C.WINFUNCTYPE(C.c_ulong,C.c_void_p)(table[2])(blob)


def instructions(assembly):
    lines = [s.strip() for s in assembly.splitlines() if s.strip() and not s.strip().startswith('//')][1:]
    result=[]
    for line in lines:
        if result and result[-1].startswith('dcl_immediateConstantBuffer') and not result[-1].endswith('}'):
            result[-1]+=' '+line
        else: result.append(line)
    return result


def chunks(code):
    assert code[:4] == b'DXBC' and struct.unpack_from('<I',code,24)[0] == len(code)
    n = struct.unpack_from('<I',code,28)[0]
    out=[]
    for at in struct.unpack_from(f'<{n}I',code,32):
        length=struct.unpack_from('<I',code,at+4)[0]
        out.append((code[at:at+4],code[at+8:at+8+length]))
    return out


def rebuild(parts):
    at=32+4*len(parts);offsets=[];payload=b''
    for name,data in parts:
        offsets.append(at);part=name+struct.pack('<I',len(data))+data;payload+=part;at+=len(part)
    code=b'DXBC'+bytes(16)+struct.pack('<III',1,at,len(parts))+struct.pack(f'<{len(parts)}I',*offsets)+payload
    return code[:4]+container_hash(code[20:])+code[20:]


def prepare_eye(code, eye):
    if hashlib.sha256(code).hexdigest()!=IDENTITY or eye not in (0,1):raise ValueError('native SSR identity/eye')
    assert container_hash(code[20:])==code[4:20]
    parts=chunks(code);assembly=disassemble(code);lines=instructions(assembly)
    changed=[];new=[]
    fixed={
        'ge r0.x, v1.x, l(0.500000)': 0xffffffff if eye else 0,
        'and r0.y, r0.x, l(0x3f000000)': 0,
        'movc r1.z, r0.x, l(2.000000), l(1.000000)': 0x40000000,
        'movc r2.x, r0.x, l(-0.500000), l(-0.000000)': 0,
        'ge r1.x, r1.y, l(0.500000)': 0,
        'movc r1.x, r1.x, l(1.000000), l(0.500000)': 0x3f800000,
    }
    found=set();packing=0
    for name,data in parts:
        if name not in (b'SHDR',b'SHEX'):new.append((name,data));continue
        words=list(struct.unpack(f'<{len(data)//4}I',data));assert words[1]==len(words)
        at=2;tokens=[]
        while at<len(words):
            n=(words[at]>>24)&127;assert n>0 and at+n<=len(words)
            tokens.append(words[at:at+n]);at+=n
        assert len(tokens)==len(lines)
        for i,(line,t) in enumerate(zip(lines,tokens)):
            if line in fixed:
                # All selected destinations are scalar temporary components
                # with one immediate register index (two operand words).
                assert (t[1]>>12)&255==0 and (t[1]>>20)&3==1
                tokens[i]=[(5<<24)|54,t[1],t[2],0x4001,fixed[line]];found.add(line)
            elif line=='mad r3.xy, r2.xyxx, l(4.000000, 2.000000, 0.000000, 0.000000), l(-1.000000, -1.000000, 0.000000, 0.000000)':
                assert t.count(0x40800000)==1;tokens[i]=[0x40000000 if w==0x40800000 else w for w in t];found.add('NDC')
            elif line=='add r3.x, r2.x, r2.x':
                assert len(t)==7;tokens[i]=[(5<<24)|54,*t[1:5]];found.add('rayOrigin')
            elif line.startswith('mad ') and line.endswith(', l(0.500000), r0.y'):
                assert t.count(0x3f000000)==1;tokens[i]=[0x3f800000 if w==0x3f000000 else w for w in t];packing+=1
            if tokens[i]!=t:changed.append(dict(instruction=i,original=line,before=t,after=tokens[i]))
        # One coarse lookup, sixteen refinement lookups, one final color UV.
        assert found==set(fixed)|{'NDC','rayOrigin'} and packing==18, (found,packing)
        output=[words[0],2+sum(map(len,tokens))]+[w for t in tokens for w in t]
        new.append((name,struct.pack(f'<{len(output)}I',*output)))
    result=rebuild(new);text=disassemble(result)
    assert len(instructions(text))==len(lines)
    return result,changed,text


def main():
    known=json.loads((ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v150-native-execution/known-programs.json').read_text())
    path=Path(known['bytecodeFiles'][IDENTITY]);code=path.read_bytes()
    records=[]
    for eye in (0,1):
        output,changes,assembly=prepare_eye(code,eye)
        target=BASE/f'native-ssr-eye{eye}.dxbc';target.write_bytes(output)
        target.with_suffix('.asm').write_text(assembly)
        records.append(dict(eye=eye,path=str(target),sha256=sha(target),changes=changes))
    (BASE/'native-ssr.json').write_text(json.dumps(dict(native=dict(path=str(path),sha256=sha(path)),
        variants=records,wholePipelineReady=False,pixelQualified=False),indent=2)+'\n')
    print(json.dumps(dict(prepared=True,instructionsChanged=[len(x['changes']) for x in records],pixelQualified=False)))


if __name__=='__main__': main()
