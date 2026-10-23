"""Audit original player vertex inputs and join their exact source-image frames.

This certifies bounded capture completeness, not replay or visual correctness.
Pixel textures were intentionally not captured: no native material replay is
implied by retaining the pixel shader bytecode for classification.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import numpy as np


def fields(path):
    out={}
    for line in path.read_text().splitlines():
        k,sep,v=line.partition('=')
        if sep:out.setdefault(k,[]).append(v)
    return out


def audit(geometry, sources, output, completed_prefix=False):
    failure = (geometry/'failure.txt').read_text().strip() if (geometry/'failure.txt').exists() else None
    if completed_prefix:
        # The first window is independently committed. Never reinterpret a
        # failed/in-flight sample or manufacture the eight-frame receipt.
        done=json.loads((sources/'burst-0/complete.json').read_text())
        assert done['complete'] and done['eyeFrames']==8 and done['nativeReferenceOnly']
        samples=4
    else:
        assert not failure, 'geometry recorder failed'
        complete=fields(geometry/'complete.txt')
        assert complete['frames']==['8'] and complete['render_policy_changed']==['0']
        samples=8
    source_frames={}
    for path in sources.glob('burst-*/frame-*/metadata.json'):
        m=json.loads(path.read_text())
        source_frames.setdefault(m['controlSequence'],[]).append((path,m))
    rows=[]
    for index in range(1,samples+1):
        meta=fields(geometry/f'sample-{index}.txt')
        one=lambda k:meta[k][0]
        assert one('hand_geometry_version') in ('101','102') and one('bundle_complete')=='1'
        assert one('original_draws_only')=='1' and one('render_policy_changed')=='0'
        assert one('source_pair_committed')=='1' and one('coverage')=='observed_player_lighting'
        assert one('pixel_shading_replay')=='0' and one('current_target_gpu_inputs')=='0'
        seq=int(one('sequence'));pair=source_frames[seq]
        assert len(pair)==2 and {m['eye'] for _,m in pair}=={0,1}
        expected=sources/f'burst-{(index-1)//4}'
        assert all(p.parent.parent==expected and int(p.parent.name.split('-')[1])//2==(index-1)%4 for p,_ in pair), 'sample is not in the committed source window'
        assert all(not m['menuOpen'] and m['sourceWidth']==int(one('width')) and m['sourceHeight']==int(one('height')) for _,m in pair)
        assert pair[0][1]['displayTime']==pair[1][1]['displayTime']
        count=int(one('draws'));assert 0<count<=48
        planes={}
        for k,values in meta.items():
            if not k.endswith('_layout'):continue
            assert len(values)==1
            width,height,fmt,bpp=map(int,values[0].split(','))
            assert width>0 and height>0 and bpp>0
            p=geometry/f'sample-{index}-{k[:-7]}.bin';data=p.read_bytes();assert len(data)==width*height*bpp
            planes[k[:-7]]=dict(bytes=len(data),sha256=hashlib.sha256(data).hexdigest())
        assert sum(p['bytes'] for p in planes.values())==int(one('payload_bytes'))<=128*1024*1024
        assert len(planes)==int(one('planes'))
        draws=[];stream_count=0
        streamed=one('hand_geometry_version')=='102'
        if streamed:
            assert 'offline_export_not_live' not in meta and 'stream-vertices' in planes
            assert one('retained_original_vertices')==one('stream_original_rasterization')=='1'
            assert one('stream_gpu_overflow')=='0' and one('stream_stride')=='32'
            assert one('stream_gpu_vertices')==one('stream_vertices')
            data=np.fromfile(geometry/f'sample-{index}-stream-vertices.bin', '<f4')
            stream=data[:int(one('stream_vertices'))*8].reshape(-1,8)
            assert np.isfinite(stream).all() and np.all(stream[:,[3,7]]==1), 'nonfinite/incomplete animated stream'
        for n in range(1,count+1):
            key=f'draw{n}';load=lambda suffix:(geometry/f'sample-{index}-{key}-{suffix}.bin').read_bytes()
            assert load('vs-bytecode')[:4]==b'DXBC'
            ps_available=meta.get(key+'_ps_metadata_available',['1'])[0]=='1'
            if ps_available:assert load('ps-bytecode')[:4]==b'DXBC'
            else:
                assert one(key+'_ps_metadata_omission')=='optional_classification_only'
                assert key+'-ps-bytecode' not in planes
            kind=int(one(key+'_kind'));assert kind in (0,2)
            indices,instances,start,base,first=map(int,one(key+'_args').split(','));assert indices>0
            if kind==0:assert instances==0;instances=1
            assert instances>0
            if streamed:
                first_stream,count_stream,instance_stream=map(int,one(key+'_stream').split(','))
                assert (first_stream,count_stream,instance_stream)==(stream_count,indices,instances)
                stream_count+=indices*instances
            index_fmt,index_offset=map(int,one(key+'_index_binding').split(','));assert index_fmt in (42,57)
            ib=load('ib');size=4 if index_fmt==42 else 2
            assert index_offset+(start+indices)*size<=len(ib)
            selected=np.frombuffer(ib,dtype='<u4' if size==4 else '<u2',count=indices,offset=index_offset+start*size).astype('i8')+base
            assert selected.min()>=0
            layout=load('layout-elements');assert len(layout)%88==0 and 0<len(layout)<=32*88
            slot_ends={};bindings=[]
            sizes={**dict.fromkeys(range(2,5),16),**dict.fromkeys(range(6,9),12),**dict.fromkeys(range(10,15),8),
                **dict.fromkeys(range(16,19),8),**dict.fromkeys(range(24,33),4),**dict.fromkeys(range(34,39),4),
                **dict.fromkeys(range(41,44),4),**dict.fromkeys(range(49,53),2),**dict.fromkeys(range(54,60),2),
                **dict.fromkeys(range(61,66),1)}
            for pos in range(0,len(layout),88):
                semantic,semantic_index,fmt,slot,offset,classification,step=struct.unpack_from('<64s6I',layout,pos)
                assert slot<32 and classification in (0,1) and fmt in sizes
                if offset==0xffffffff:offset=slot_ends.get(slot,0)
                end=offset+sizes[fmt];slot_ends[slot]=end
                stride,binding_offset=map(int,one(key+f'-vb{slot}_binding').split(','));vb=load(f'vb{slot}')
                # Step zero broadcasts one instance element; otherwise the
                # first-instance offset is added after division by step rate.
                last=int(selected.max()) if classification==0 else first+(instances-1)//step if step else first
                assert binding_offset+last*stride+end<=len(vb), f'{key}: vertex range outside recorded buffer'
                bindings.append(dict(semantic=semantic.split(b'\0')[0].decode(),slot=slot,stride=stride,offset=offset))
            resources=meta.get(key+'_vs_resource',[])
            for r in resources:
                _,kind_r,slot,count_r=r.split(',');kind_r,slot,count_r=map(int,(kind_r,slot,count_r))
                assert kind_r in (0,2,3,5,7)
                for s in range(slot,slot+count_r):
                    if kind_r==0:assert f'{key}-vs-b{s}' in planes
                    elif kind_r==3:assert key+f'_vs_sampler{s}' in meta
                    else:assert f'{key}-vs-t{s}' in planes and key+f'-vs-t{s}_view' in meta
            draws.append(dict(draw=n,geometry=one(key+'_geometry'),indices=indices,instances=instances,bindings=bindings,pixelShaderBytecodeAvailable=ps_available))
        if streamed:assert stream_count==len(stream)
        rows.append(dict(sample=index,sequence=seq,sourceFrames=[str(p) for p,_ in pair],draws=draws,planes=planes,
                         retainedOriginalVertices=streamed,streamVertices=stream_count))
    output.mkdir(parents=True,exist_ok=False)
    result=dict(schema=102 if all(r['retainedOriginalVertices'] for r in rows) else 101,complete=True,frames=rows,originalDrawsOnly=True,pixelMaterialReplayAvailable=False,
                runtimeEligible=False,performanceRepresentative=False,
                selection='completed-prefix' if completed_prefix else 'full',
                captureComplete=not completed_prefix and not failure,captureFailure=failure)
    (output/'audit.json').write_text(json.dumps(result,indent=2)+'\n')
    print(f'PASS {len(rows)} geometry frames matched to exact source pairs; {sum(len(r["draws"]) for r in rows)} draws; not a replay/quality certificate.')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('geometry','sources','output'):p.add_argument(name,type=Path)
    p.add_argument('--completed-prefix',action='store_true',help='Validate only the first committed four-frame window, without certifying the full run')
    a=p.parse_args();audit(a.geometry,a.sources,a.output,a.completed_prefix)
