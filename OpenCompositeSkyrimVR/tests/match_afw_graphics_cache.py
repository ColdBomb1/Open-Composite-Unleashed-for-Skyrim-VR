"""Read-only cache lookup for V85 graphics fingerprints. Never changes caches.

Matches remain candidates: only fingerprint/length were captured in-game.
Preserved bytecode and SHA256 allow subsequent exact comparison/reflection.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def fnv(data):
    h=14695981039346656037
    for b in data:h=((h^b)*1099511628211)&0xffffffffffffffff
    return h


def match(report, cache, output, archive=None):
    if not report['validInventory']:raise ValueError('requires valid V85 inventory')
    output.mkdir(exist_ok=False)
    targets={(v['hash'],v['bytes']) for v in report['identities'].values() if v['hash']}
    sizes={v[1] for v in targets};matches=[]
    def check(data,source,offset=0):
        if len(data)<32 or data[:4]!=b'DXBC' or struct.unpack_from('<I',data,24)[0]!=len(data):return
        key=(fnv(data),len(data))
        if key not in targets:return
        digest=hashlib.sha256(data).hexdigest();name=digest+'.dxbc'
        (output/name).write_bytes(data)
        matches.append(dict(hash=key[0],bytes=key[1],sha256=digest,file=name,source=str(source),offset=offset))
    # CS uses .vso/.pso for graphics and .cso for compute. Restricting this
    # lookup to compute files silently misses the very passes being audited.
    for p in sorted(cache.rglob('*')):
        if p.suffix.lower() in ('.vso','.pso','.cso') and p.is_file() and p.stat().st_size in sizes:check(p.read_bytes(),p)
    archive_sha=None
    if archive:
        data=archive.read_bytes();archive_sha=hashlib.sha256(data).hexdigest();pos=0
        while True:
            pos=data.find(b'DXBC',pos)
            if pos<0:break
            if pos+32<=len(data):
                n=struct.unpack_from('<I',data,pos+24)[0]
                if n in sizes and pos+n<=len(data):check(data[pos:pos+n],archive,pos)
            pos+=4
    found={(r['hash'],r['bytes']) for r in matches}
    result=dict(matches=matches,missing=[dict(hash=h,bytes=n) for h,n in sorted(targets-found)],
                archiveSha256=archive_sha,limits=__doc__)
    (output/'matches.json').write_text(json.dumps(result,indent=2)+'\n');return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('report',type=Path);p.add_argument('cache',type=Path);p.add_argument('output',type=Path);p.add_argument('--archive',type=Path)
    a=p.parse_args();r=match(json.loads(a.report.read_text()),a.cache,a.output,a.archive)
    print(json.dumps(dict(matches=len(r['matches']),missing=len(r['missing']))))
