"""Expected HDR inputs from native reflection or stripped executable declarations."""
import json
import afw_native_hdr_batch as hdr
from analyze_afw_native_execution import binding_kind


def input_descriptors(bindings,resources):
    result=[];seen=set()
    for b in bindings:
        if binding_kind(b)!=1:continue
        view=b.get('view');assert view and view['dimension']==4, 'HDR input is not a recorded 2D view'
        rid=view['resource']
        if rid in seen:continue
        seen.add(rid);d=resources[rid]
        assert d['kind']==3 and d['width']>0 and d['height']>0 and d['format']==26
        for eye in range(2 if d['width']%2 else 1):
            result.append(dict(width=d['width'],height=d['height'],format=d['format'],eye=eye))
    assert result,'missing native HDR input bindings'
    return result


def expected_hdr(folder):
    result=hdr.expected(folder)
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        states={};resources={};targets={}
        for line in path.open():
            r=json.loads(line);key=path.parent.name,r.get('frame');event=r.get('event')
            if event=='state':states[r['id']]=r
            elif event=='resource':resources[r['id']]=r
            elif event=='native_targets':targets[key]={s['resource']:(s['kind'],s['target']) for s in r['slots']}
            elif event=='command' and key in result:
                s=states[r['state']];code=(s.get('ps') or {}).get('sha256')
                names=[n for n,(h,_,_) in hdr.PROGRAMS.items() if h==code]
                if not names:continue
                _,target=targets[key][s['outputs'][0]['resource']]
                name=next(n for n in names if target in hdr.PROGRAMS[n][1])
                result[key][name]['repeatInputs']=input_descriptors(s['ps']['bindings'],resources)
    return result
