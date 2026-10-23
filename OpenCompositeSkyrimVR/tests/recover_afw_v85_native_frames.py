"""Explicit offline recovery for V85's missing native PostFrame labels only.

The Input world hook's query_(true) requires enabled AFW, so native frames
never reach BindFrame. EndFrame reports exactly one failure per unbound frame.
This function aligns both complete chronological streams, checks every AFW
anchor, and requires the ordinary draw/copy reports plus all per-frame event
conservation checks to pass. It never modifies raw logs or the strict report.
Recovered native labels are derived evidence, not observed Input identities.
"""
from collections import Counter
import hashlib
from afw_runtime_profile_report import fields
from afw_post_draw_report import report


def recover(input_log, backend_log, minimum=64):
    strict=report(input_log,backend_log,minimum)
    if strict['validInventory']:raise ValueError('recovery is only for the V85 native-label defect')
    if not strict['drawCosts']['validAttribution'] or not strict['copyCosts']['validAttribution']:raise ValueError('enclosing evidence invalid')
    post=[fields(l) for l in input_log.splitlines() if 'AFW PostFrame V85 ' in l]
    backend=[fields(l) for l in backend_log.splitlines() if 'AFW Work frame ' in l]
    summary=[fields(l) for l in input_log.splitlines() if 'AFW PostLedger V85 ' in l]
    if len(summary)!=1 or not post or len(post)!=len(backend):raise ValueError('incomplete frame streams')
    if [int(f['id']) for f in post]!=list(range(1,len(post)+1)):raise ValueError('noncontiguous frame stream')
    sequences=[int(f['seq']) for f in backend]
    if sequences!=sorted(set(sequences)):raise ValueError('backend not chronological')
    mapping=[];anchors=[]
    for p,b in zip(post,backend):
        unknown=(int(p['seq']),int(p['eye']))==(0,2)
        if unknown:
            if b['mode']!='native' or int(b['phase']) not in (0,3):raise ValueError('unbound AFW frame')
            mapping.append(dict(frame=int(p['id']),sequence=int(b['seq']),eye=int(b['eye']),phase=int(b['phase'])))
        else:
            if b['mode']!='afw' or (int(p['seq']),int(p['eye']))!=(int(b['seq']),int(b['eye'])):raise ValueError('AFW frame anchor mismatch')
            anchors.append(int(p['id']))
    if not mapping or not anchors or int(summary[0]['failures'])!=len(mapping):raise ValueError('unexplained failure count')
    if int(summary[0]['complete'])!=1 or int(summary[0]['frames'])!=len(post):raise ValueError('incomplete catalog')
    derived={r['frame']:r for r in mapping};normalized=[]
    for line in input_log.splitlines():
        if 'AFW PostFrame V85 ' in line:
            f=fields(line);row=derived.get(int(f['id']))
            if row:line=line.replace('seq=0 eye=2',f"seq={row['sequence']} eye={row['eye']}")
        elif 'AFW PostLedger V85 ' in line:
            line=line.replace('failures='+str(len(mapping))+' ','failures=0 ')
        normalized.append(line)
    recovered=report('\n'.join(normalized),backend_log,minimum)
    if not recovered['validInventory']:raise ValueError('recovered event checks failed: '+str(recovered['invalidReasons']))
    recovered['recovery']=dict(kind='V85_missing_native_world_labels',strictInventoryValid=False,
        strictInvalidReasons=strict['invalidReasons'],rawFailureCount=len(mapping),derivedNativeFrames=mapping,
        observedAfwFrameAnchors=anchors,rawInputSha256=hashlib.sha256(input_log.encode()).hexdigest(),
        rawBackendSha256=hashlib.sha256(backend_log.encode()).hexdigest(),limits=__doc__)
    return recovered
