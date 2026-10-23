"""Join sampled output resources to observed public D3D allocation callers."""
from collections import defaultdict
from afw_native_targets import analyze

def analyze_creations(rows, include_texture_transfers=False, *, allow_offscreen_compact=False):
    ownership=analyze(rows, allow_offscreen_compact=allow_offscreen_compact)
    resources={r['id']:r for r in rows if r['event']=='resource'}
    uses=defaultdict(list)
    for p in ownership['issuedPasses']:
        for resource in p['boundOutputs']:
            uses[resource].append(dict(phase=p['phase'],programs=p['programs'],commands=p['commands']))
    if include_texture_transfers:
        closed={(r['phase'],r['frame']) for r in ownership['closedFrames']}
        writes={'CopyResource','CopySubresourceRegion','CopySubresourceRegion1','ResolveSubresource',
                'UpdateSubresource','UpdateSubresource1','GenerateMips','ClearRenderTargetView',
                'ClearUnorderedAccessViewUint','ClearUnorderedAccessViewFloat','ClearDepthStencilView',
                'ClearView','DiscardResource','DiscardView','DiscardView1'}
        transfers=defaultdict(int)
        for op in rows:
            if op['event']!='resource_operation' or (op['phase'],op['frame']) not in closed:
                continue
            operation=op['operation']
            if operation=='Map':
                if op.get('result',-1)&0x80000000 or op.get('mapType') not in (2,3,4,5):continue
            elif operation not in writes:continue
            resource=op.get('destination') or (op.get('view') or {}).get('resource')
            if not resource:continue
            assert resource in resources, 'transfer destination missing descriptor'
            if resources[resource]['kind'] not in (3,4):continue
            transfers[resource,op['phase'],operation]+=1
        for (resource,phase,operation),count in transfers.items():
            uses[resource].append(dict(phase=phase,operation=operation,commands=count))
    outputs=[];missing=[];errors=[];modules=set()
    for resource,passes in sorted(uses.items()):
        row=resources[resource];origin=row.get('creation',{})
        if not origin.get('available'):
            missing.append(resource);continue
        kind=row['kind'];words=origin['requestedDescriptor']
        expected={1:6,3:11,4:9}
        if kind not in expected or len(words)!=expected[kind] or origin['kind']!=kind or not origin['stack']:
            errors.append(dict(resource=resource,reason='invalid_creation_descriptor'));continue
        fields={1:dict(bytes=0,usage=1,bind=2,misc=4,stride=5),
                3:dict(width=0,height=1,mips=2,arraySize=3,format=4,samples=5,quality=6,usage=7,bind=8,misc=10),
                4:dict(width=0,height=1,depth=2,mips=3,format=4,usage=5,bind=6,misc=8)}[kind]
        for field,index in fields.items():
            if field not in row or (field=='mips' and words[index]==0):continue
            if row[field]!=words[index]:errors.append(dict(resource=resource,reason='requested_vs_actual_descriptor',field=field))
        for frame in origin['stack']:
            if 'module' in frame:modules.add(frame['module'])
        outputs.append(dict(resource=resource,descriptor={k:v for k,v in row.items() if k not in ('event','creation')},
            creation=origin,passes=passes))
    return dict(closedOutputResources=len(uses),creationLinkedOutputs=len(outputs),
        textureTransfersIncluded=include_texture_transfers,
        missingOutputOrigins=missing,errors=errors,outputs=outputs,modules=sorted(modules),
        completeOutputProvenance=not missing and not errors,
        compactOwnershipAuthorized=False,performanceMeasured=False)
