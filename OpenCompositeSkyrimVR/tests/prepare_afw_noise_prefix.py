"""Extract the executed noise prefix from an existing material PS, without recompiling it."""
import hashlib
import re
import struct
from prepare_afw_native_ssr import chunks, disassemble, instructions, rebuild


def extract(code):
    lines = instructions(disassemble(code))
    peaks = [i for i,s in enumerate(lines) if s.startswith('mul ') and '52.982918' in s]
    if not peaks:
        raise ValueError('no recognized first interleaved-noise prefix')
    end = peaks[0]+1
    match = re.fullmatch(r'frc (r(\d+)\.([xyzw])), \1', lines[end])
    if not match or any(re.match(r'(if_|loop|switch|ret|discard)', s) for s in lines[:end]):
        raise ValueError('noise prefix is not straight-line or has changed form')
    register, component = int(match[2]), 'xyzw'.index(match[3])
    parts=[]
    for name,data in chunks(code):
        if name==b'OSGN':
            data=struct.pack('<I',1)+data[4:]
        if name not in (b'SHDR',b'SHEX'):
            parts.append((name,data));continue
        w=list(struct.unpack(f'<{len(data)//4}I',data));assert w[0]>>16==0 and w[1]==len(w)
        stream=[];at=2
        while at<len(w):
            n=w[at+1] if w[at]&0x7ff==53 else (w[at]>>24)&127
            assert n and at+n<=len(w)
            stream.append(w[at:at+n]);at+=n
        assert len(stream)==len(lines)
        keep=lambda s:not (s.startswith(('dcl_sampler ','dcl_resource_')) or re.match(r'dcl_output o[1-9]',s))
        body=[x for s,ins in zip(lines[:end+1],stream[:end+1]) if keep(s) for x in ins]
        # mov oN.xyzw, rNoise.<scalar swizzle>; ret. Keep original signatures.
        source=2 | (1<<2) | (sum(component<<(2*k) for k in range(4))<<4) | (1<<20)
        for line in lines:
            output=re.fullmatch(r'dcl_output o(0)\.xyzw',line)
            if output:body += [(5<<24)|54,0x1020f2,int(output[1]),source,register]
        body += [(1<<24)|62]
        parts.append((name,struct.pack(f'<{len(body)+2}I',w[0],len(body)+2,*body)))
    result=rebuild(parts)
    after=instructions(disassemble(result))
    prefix=[s for s in lines[:end+1] if keep(s)]
    assert after[:len(prefix)]==prefix
    return result,dict(sourceSHA256=hashlib.sha256(code).hexdigest(),unchangedPrefixInstructions=len(prefix),
                       unusedResourceAndOutputDeclarationsRemoved=True,
                       noiseRegister=match[1],suffix=after[len(prefix):])
