"""World-frame selection and auxiliary-mask checks for V223 and later."""
import json
import afw_native_water_raster as previous
from afw_native_water_mask import MASK_VS,MASK_PS
read=previous.read

def select_world_water(events,geometry):
    keys={(r['run'],r['frame']) for r in geometry['expected']}
    selected=[r for r in events if (r['run'],r['frame']) in keys]
    excluded=[r for r in events if (r['run'],r['frame']) not in keys]
    unexpected=any(r['report'].get('nativeWaterRaster',{}).get('draws',0) for r in excluded)
    valid=(geometry['complete'] and len(keys)==2 and
           {(r['run'],r['frame']) for r in selected}==keys and
           not unexpected and previous.water_acceptance(selected))
    return dict(complete=bool(valid),frames=selected,
        excludedNonWorldFrames=[dict(run=r['run'],frame=r['frame']) for r in excluded],
        unexpectedWorldWater=bool(unexpected),selection='independent geometry frame identities',
        performanceMeasured=False)


def analyze_masks(folder):
    streams={};owners={};depths={};expected={}
    for file in (folder/'runtime').glob('*/compact-scene.jsonl'):
        for line in file.open():
            row=json.loads(line);key=(file.parent.name,row.get('frame'))
            if row.get('event')=='native_water_mask_end':owners[key]=row
            if row.get('event')=='native_coordinate_depth_end':depths[key]=row['report']
            if row.get('event')=='depth_stream_end':streams[key]=row
    # Only bounded world frames have an independent owner.
    expected={k:0 for k in owners}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        states={};roots={}
        for line in file.open():
            row=json.loads(line);key=(file.parent.name,row.get('frame'))
            if row.get('event')=='state':states[row['id']]=row
            if row.get('event')=='native_targets':
                roots[key]=next(s['resource'] for s in row['slots'] if s['kind']==1 and s['target']==0)
            if row.get('event')!='command' or key not in expected or row.get('kind') not in (2,3):continue
            s=states[row['state']]
            if (s.get('vs') or {}).get('sha256')!=MASK_VS or (s.get('ps') or {}).get('sha256')!=MASK_PS:continue
            outputs=s.get('outputs',[])
            assert len(outputs)==8 and all(outputs[:2]) and not any(outputs[2:]),'Unexpected native water mask layout'
            assert (s.get('depth') or {}).get('resource')==roots[key],'Unexpected native water mask depth'
            expected[key]+=1
    return mask_acceptance(expected,owners,depths,streams,
        auxiliary_colors=3 if read(folder/'scene-job.json').get('connectedShadowMask') else 2)


def mask_acceptance(expected,owners,depths,streams,auxiliary_colors=2):
    valid=len(expected)==2 and set(expected)==set(owners)==set(depths)
    rows=[]
    for key,count in expected.items():
        owner=owners.get(key,{});report=owner.get('report',{});depth=depths.get(key,{})
        valid &= (count>0 and owner.get('delegatedDraws')==report.get('draws')==count and
            report.get('nativeColorSeeds')==0 and not report.get('failure') and
            report.get('consumerFlushes',0)>0 and depth.get('waterMaskDraws')==count and
            depth.get('waterMaskPrograms')=={MASK_PS:count})
        rows.append(dict(run=key[0],frame=key[1],expectedDraws=count,owner=owner))
    selected=[streams[k] for k in expected if k in streams]
    valid &= all(s['report'].get('auxiliaryColorCount')==auxiliary_colors for s in selected)
    valid &= previous.water_acceptance(selected)
    return dict(complete=bool(valid),frames=rows,removedTranslatedMaskDraws=sum(expected.values()),performanceMeasured=False)
