"""Offline source-only resolve of recent and older validated reconstructions.

No native target planes enter the merge. Older history can fill holes only; it
never replaces a current/recent sample and remains separately labelled (alpha 96).
This CPU reference is not a runtime implementation or performance measurement.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from audit_afw_source_canvas_capture import texture
from prepare_afw_source_canvas_replay import write_texture


def combine(recent_inputs, recent, older_inputs, older, output):
    a=json.loads((recent_inputs/'manifest.json').read_text())
    b=json.loads((older_inputs/'manifest.json').read_text())
    assert a['targetNativeGPUInputs']==b['targetNativeGPUInputs']==0
    assert a['separatePlayerGeometry'] and b['separatePlayerGeometry']
    output.mkdir(parents=True,exist_ok=False);rows=[]
    for row,old in zip(a['cases'],b['cases']):
        name=row['name'];assert old['name']==name and row['targetMetadata']==old['targetMetadata']
        assert row['sourceMetadata']==old['sourceMetadata'] and row['inputs']==old['inputs']
        assert row.get('historyAgeFrames',1)==1 and old['historyAgeFrames']==3
        c=texture(recent/name/'finished-color.afw',(28,));d=texture(recent/name/'finished-depth.afw',(41,))
        oc=texture(older/name/'finished-color.afw',(28,));od=texture(older/name/'finished-depth.afw',(41,))
        assert np.array_equal(texture(recent/name/'current-color.afw',(28,)),texture(older/name/'current-color.afw',(28,)))
        select=(c[:,:,3]==0)&(oc[:,:,3]>0)
        assert np.all(oc[select,3]==128),'older resolve introduced a different current sample'
        color=np.array(c);depth=np.array(d);color[select]=oc[select];color[select,3]=96;depth[select]=od[select]
        dest=output/name;dest.mkdir();write_texture(dest/'finished-color.afw',color,28);write_texture(dest/'finished-depth.afw',depth,41)
        rows.append(dict(name=name,olderPixels=int(select.sum()),olderIntervalMs=old['historyIntervalMs']))
    result=dict(cases=rows,nativeTargetGPUInputs=0,newestSamplesPreserved=True,olderFrameAge=3,
                elapsedAgeGateApplied=False,cpuResolveOnly=True,qualityValidated=False,performanceRepresentative=False)
    (output/'merge.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['recent_inputs','recent','older_inputs','older','output']:p.add_argument(name,type=Path)
    a=p.parse_args();combine(a.recent_inputs,a.recent,a.older_inputs,a.older,a.output)
