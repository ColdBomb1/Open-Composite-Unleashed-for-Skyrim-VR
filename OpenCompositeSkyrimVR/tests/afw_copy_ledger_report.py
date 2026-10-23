"""V81 copy provenance joined to V79 exclusive timings on diagnostic frames only.

Bound compute slots are potential dependencies, not proof of shader access or
ordered lifetimes. Draws, deferred command lists, and Copy*1 APIs are outside
this inventory. Requested shaders precede accepted AFW substitutions. Costs
include instrumentation/scheduling gaps; use ordinary ABBA for net performance.
"""
import argparse
from collections import Counter
import json
import re
from pathlib import Path
from afw_retained_rendering_report import report as retained_report

def fields(line):return dict(re.findall(r'(\w+)=([^\s]+)',line))
def vector(value,n):
    v=[int(x) for x in value.split(',')]
    if len(v)!=n or any(x<0 or x>0xffffffff for x in v):raise ValueError('invalid vector')
    return v
def integer(f,key):
    v=int(f[key])
    if v<0:raise ValueError('negative '+key)
    return v

def report(input_log,backend_log,minimum=64):
    retained=retained_report(input_log,backend_log,minimum)
    errors=[];resources={};copies={};bindings=[];summaries=[];timed=Counter();compute_events=0
    if not retained['validAttribution']:errors.append('Invalid enclosing attribution')
    try:
        for line in input_log.splitlines():
            f=fields(line)
            if 'AFW CopyResource V81 ' in line:
                r={k:integer(f,k) for k in ('id','dimension','width','height','depth','format','mips','array','samples','bind','usage','misc','cpu')};r['name']=f['name'];idx=r['id']
                if not 0<idx<=512 or idx in resources or r['dimension'] not in (1,2,3,4) or not r['width']:raise ValueError('invalid/duplicate resource')
                resources[idx]=r
            elif 'AFW CopyCall V81 ' in line:
                c={k:integer(f,k) for k in ('id','kind','src','dst','srcSub','dstSub','hasBox','rva','flags','observed')};c.update(offset=vector(f['offset'],3),box=vector(f['box'],6),module=f['module']);idx=c['id']
                if not 1024<=idx<1280 or idx in copies or c['kind'] not in (1,2) or c['hasBox'] not in (0,1) or c['observed']==0:raise ValueError('invalid/duplicate copy')
                if (not c['hasBox'] and any(c['box'])) or (c['hasBox'] and any(c['box'][i]>c['box'][i+3] for i in range(3))):raise ValueError('invalid copy box')
                if c['kind']==1 and (c['hasBox'] or any(c['offset']) or c['srcSub'] or c['dstSub']):raise ValueError('full copy has region fields')
                copies[idx]=c
            elif 'AFW CopyBinding V81 ' in line:
                b={k:integer(f,k) for k in ('shader','kind','slot','resource','format','dimension')};b['range']=vector(f['range'],6)
                if b['kind'] not in (0,1) or b['slot']>=(64 if b['kind'] else 128) or b in bindings:raise ValueError('invalid/duplicate binding')
                bindings.append(b)
            elif 'AFW CopyLedger V81 ' in line:
                summaries.append({k:integer(f,k) for k in ('resources','copies','bindings','failures','copyEvents','computeEvents','complete')})
        if len(summaries)!=1:raise ValueError('missing/duplicate completion')
        summary=summaries[0]
        if summary['complete']!=1 or summary['failures']:raise ValueError('incomplete or overflowed ledger')
        if (summary['resources'],summary['copies'],summary['bindings'])!=(len(resources),len(copies),len(bindings)):raise ValueError('catalog counts')
        if set(resources)!=set(range(1,len(resources)+1)) or set(copies)!=set(range(1024,1024+len(copies))):raise ValueError('noncontiguous identity')
        if not copies:raise ValueError('empty copy inventory')
        for c in copies.values():
            if c['src'] not in resources or c['dst'] not in resources:raise ValueError('unresolved resource')
        for b in bindings:
            if b['resource'] not in resources:raise ValueError('unresolved binding resource')
        if sum(c['observed'] for c in copies.values())!=summary['copyEvents']:raise ValueError('copy event count')
        for line in backend_log.splitlines():
            if 'AFW Work render detail ' not in line:continue
            f=fields(line);idx=int(f['id']);calls=int(f['calls'])
            if f['stage']=='game_transfers':
                if idx>=1024:
                    if idx not in copies:raise ValueError('unresolved timed copy')
                    timed[idx]+=calls
                elif idx not in (3,4,5,6):raise ValueError('unresolved timed copy category')
            elif f['stage'] in ('game_deferred','game_burley','game_shadow_raymarch','game_other_compute'):compute_events+=calls
        if any(timed[idx]!=c['observed'] for idx,c in copies.items()):raise ValueError('observed/timed copy mismatch')
        if compute_events!=summary['computeEvents']:raise ValueError('observed/timed compute mismatch')
    except (KeyError,ValueError,TypeError,OverflowError) as ex:errors.append('Invalid copy ledger: '+str(ex))
    modes={}
    for mode,items in retained['modes'].items():
        rows=[]
        for item in items:
            if item['stage']!='game_transfers' or item['id']<1024:continue
            c=copies.get(item['id'],{});row=dict(item,copy=c)
            row['source']=resources.get(c.get('src'),{});row['destination']=resources.get(c.get('dst'),{})
            row['boundComputeSlots']=[dict(b,shaderInfo=retained['shaderCatalog'].get(b['shader'],{})) for b in bindings if b['resource'] in (c.get('src'),c.get('dst'))]
            row['callerKnown']=bool(c.get('flags',0)&1)
            row['identityKnown']=bool(row['source'] and row['destination'] and row['callerKnown'])
            operation={1:'CopyResource',2:'CopySubresourceRegion'}.get(c.get('kind'),'unresolved')
            row['label']=f"{operation}: resource {c.get('src','?')} -> {c.get('dst','?')} at {c.get('module','unresolved')}+{c.get('rva',0):x}"
            rows.append(row)
        modes[mode]=rows
    return dict(schema=1,validAttribution=not errors,invalidReasons=sorted(set(errors)),modes=modes,resources=resources,copies=copies,bindings=bindings,
        summary=summaries[0] if len(summaries)==1 else {},retained=retained,limits=__doc__)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=report(a.input.read_text(encoding='utf-8-sig'),a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(dict(validAttribution=r['validAttribution'],invalidReasons=r['invalidReasons'])))
    raise SystemExit(0 if r['validAttribution'] else 1)
