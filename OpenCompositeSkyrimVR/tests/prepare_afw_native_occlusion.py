"""Compact native occlusion boxes without changing object/UAV indexing."""
import hashlib
import json
import struct
from pathlib import Path
from prepare_afw_native_ssr import BASE, ROOT, chunks, container_hash, disassemble, instructions, rebuild
from verify_afw_compact_boundaries import sha

VS='ca531f29219dd4705b604ed978443871d69711b4eeccbd81a8ac1c2097bd0800'
PS='2940ecf6d70576bbbc922e116ccc5c62d9dc4c4f9173e818e5c5923b0b12bf84'


def prepare(code, eye):
    if hashlib.sha256(code).hexdigest()!=VS or eye not in (0,1):raise ValueError('native occlusion identity/eye')
    assert container_hash(code[20:])==code[4:20]
    lines=instructions(disassemble(code));parts=[];changes=[]
    values={
        'and [precise(x)] r0.x, v2.x, l(1)':eye,
        'add [precise(z)] r0.z, cb13[0].y, l(1.000000)':0x3f800000,
        'mov o1.x, r0.w':0x3f800000,
        'mov o1.y, r0.z':0x3f800000,
    }
    seen=set()
    for kind,data in chunks(code):
        if kind not in (b'SHDR',b'SHEX'):parts.append((kind,data));continue
        words=list(struct.unpack(f'<{len(data)//4}I',data));at=2;tokens=[]
        while at<len(words):
            n=(words[at]>>24)&127
            if not n and (words[at]&2047)==53:n=words[at+1] # immediate constant data
            assert n>0 and at+n<=len(words);tokens.append(words[at:at+n]);at+=n
        assert len(lines)==len(tokens)
        for i,(line,t) in enumerate(zip(lines,tokens)):
            if line in values:
                tokens[i]=[(5<<24)|54,t[1],t[2],0x4001,values[line]];seen.add(line)
            elif line=='mad o0.x, r1.x, l(0.500000), r0.x':
                tokens[i]=[(5<<24)|54,*t[1:5]];seen.add('placement')
            if tokens[i]!=t:changes.append(dict(instruction=i,original=line,before=t,after=tokens[i]))
        assert seen==set(values)|{'placement'}
        out=[words[0],2+sum(map(len,tokens))]+[w for t in tokens for w in t]
        parts.append((kind,struct.pack(f'<{len(out)}I',*out)))
    output=rebuild(parts);assert len(instructions(disassemble(output)))==len(lines)
    return output,changes


def main():
    known=json.loads((ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v150-native-execution/known-programs.json').read_text())['bytecodeFiles']
    source=Path(known[VS]);pixel=Path(known[PS]);assert sha(pixel)==PS
    variants=[]
    for eye in (0,1):
        output,changes=prepare(source.read_bytes(),eye);target=BASE/f'native-occlusion-eye{eye}.dxbc';target.write_bytes(output)
        target.with_suffix('.asm').write_text(disassemble(output))
        variants.append(dict(eye=eye,path=str(target),sha256=sha(target),changes=changes))
    report=dict(native=dict(path=str(source),sha256=sha(source)),pixel=dict(path=str(pixel),sha256=sha(pixel)),
                variants=variants,requiresStereoEnabledOne=True,requiresHalfInstanceCount=True,
                pixelQualified=False,wholePipelineReady=False)
    (BASE/'native-occlusion.json').write_text(json.dumps(report,indent=2)+'\n')
    print('Prepared two occlusion variants; object indices preserved, pixel qualification pending')


if __name__=='__main__':main()
