"""V85 small-draw context and ordered compute/transfer observations.

Small direct draws are not necessarily fullscreen. Declared/bound PS inputs
are possible reads, not proof of execution. Unknown reflection retains all
bound inputs. VS/GS inputs, PS UAVs, constants, clears' resources, DrawAuto,
command lists and copies outside the existing observer are not modeled.
The stream has ordinal gaps for other markers/draws; it is not whole-frame
liveness evidence. Compute bindings remain a per-shader union before routing.
Fingerprints narrow cache searches; a hash alone does not authorize replacement.
Diagnostic costs contain observer/marker/queue overhead; use ordinary ABBA
for net savings. State variants share a draw cost; never duplicate that cost.
"""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import struct
from afw_copy_ledger_report import fields, vector, report as copy_report
from afw_draw_cost_report import report as draw_report

STAGES = {24: 'game_deferred', 25: 'game_burley', 26: 'game_shadow_raymarch',
          27: 'game_other_compute', 29: 'game_transfers', 31: 'game_draws'}


def parse(input_log, backend_log, draws, resources, copies, objects):
    result = dict(identities={}, states={}, methods={}, frames={}, events=[], summary={})
    errors = []
    try:
        for line in input_log.splitlines():
            if ' V85 ' not in line: continue
            f = fields(line)
            if 'AFW PostMethod V85 ' in line:
                idx = int(f['id'])
                if idx <= 0 or idx in result['methods']: raise ValueError('invalid/duplicate method')
                result['methods'][idx] = f['name']
            elif 'AFW DrawIdentity V85 ' in line:
                r = {k: int(v) for k, v in f.items()}; idx = r['id']
                if idx not in objects or idx in result['identities'] or any(v < 0 for v in r.values()): raise ValueError('invalid/duplicate graphics identity')
                if bool(r['bytes']) != bool(r['hash']): raise ValueError('partial bytecode identity')
                if int(objects[idx]['kind']) == 4:
                    if r['resource'] not in resources or r['bytes']: raise ValueError('unresolved output resource')
                elif r['resource']: raise ValueError('shader has resource identity')
                result['identities'][idx] = r
            elif 'AFW PostState V85 ' in line:
                vectors = dict(raster=10, depth=13, blend=66, factor=4, usage=7)
                r = {k: vector(v, vectors[k]) if k in vectors else int(v) for k, v in f.items()}; idx = r['id']
                if idx <= 0 or idx in result['states'] or r['draw'] not in draws or r['observed'] <= 0: raise ValueError('invalid/duplicate state')
                if not 0 <= r['viewports'] <= 16 or not 0 <= r['scissors'] <= 16 or not 0 <= r['samplerMask'] < 65536: raise ValueError('invalid state bounds')
                r.update(viewportRows={}, scissorRows={}, samplerRows={}, bindings=[])
                result['states'][idx] = r
            elif any('AFW '+name+' V85 ' in line for name in ('PostViewport', 'PostScissor', 'PostSampler', 'PostBinding')):
                r = result['states'][int(f['state'])]; slot = int(f['slot'])
                if 'PostBinding ' in line:
                    b = {k: vector(v, 6) if k == 'range' else int(v) for k, v in f.items()}
                    limits = {0:128, 1:8, 2:1}
                    if b['kind'] not in limits or not 0 <= slot < limits[b['kind']] or b['resource'] not in resources: raise ValueError('unresolved/invalid binding')
                    if any((x['kind'], x['slot']) == (b['kind'], slot) for x in r['bindings']): raise ValueError('duplicate binding')
                    if b['kind'] == 0 and r['usage'][5] and not (r['usage'][slot//32] & (1 << (slot%32))): raise ValueError('undeclared input')
                    r['bindings'].append(b)
                else:
                    name, n = ('viewportRows',6) if 'PostViewport ' in line else ('scissorRows',4) if 'PostScissor ' in line else ('samplerRows',13)
                    if slot < 0 or slot >= 16 or slot in r[name]: raise ValueError('duplicate/invalid state slot')
                    r[name][slot] = vector(f['words'],n)
            elif 'AFW PostFrame V85 ' in line:
                r = {k: int(v) for k,v in f.items()}; idx = r['id']
                if idx <= 0 or idx in result['frames'] or r['seq'] <= 0 or r['eye'] not in (0,1): raise ValueError('invalid/duplicate frame')
                result['frames'][idx] = r
            elif 'AFW PostEvent V85 ' in line:
                r = {k: int(v) for k,v in f.items()}
                if r['id'] != len(result['events'])+1: raise ValueError('event identity order')
                result['events'].append(r)
            elif 'AFW PostLedger V85 ' in line:
                if result['summary']: raise ValueError('duplicate completion')
                result['summary'] = {k:int(v) for k,v in f.items()}
        summary = result['summary']
        if summary.get('complete') != 1 or summary.get('failures') != 0: raise ValueError('missing/failed completion')
        for key in ('states','frames','events'):
            if not summary[key] or summary[key] != len(result[key]): raise ValueError('catalog count '+key)
        if set(result['identities']) != set(objects): raise ValueError('missing graphics identities')
        for key in ('states','frames','methods'):
            if set(result[key]) != set(range(1,len(result[key])+1)): raise ValueError('noncontiguous '+key)
        timed = Counter(); backend_frames = set()
        for line in backend_log.splitlines():
            if 'AFW Work render detail ' not in line: continue
            f = fields(line); frame = (int(f['seq']), int(f['eye'])); backend_frames.add(frame)
            if f['stage'] in STAGES.values(): timed[(frame, f['stage'], int(f['id']))] += int(f['calls'])
        if {(f['seq'],f['eye']) for f in result['frames'].values()} != backend_frames or len(backend_frames) != len(result['frames']): raise ValueError('diagnostic frame identity mismatch')
        seen = Counter(); frame_events = Counter(); state_events = Counter(); last = {}; last_frame = 0
        for e in result['events']:
            frame = result['frames'][e['frame']]; key = (frame['seq'], frame['eye'])
            if e['frame'] < last_frame or e['ordinal'] <= last.get(e['frame'],0): raise ValueError('event order mismatch')
            last_frame=e['frame'];last[e['frame']]=e['ordinal'];frame_events[e['frame']]+=1
            name=STAGES[e['stage']];seen[(key,name,e['key'])]+=1
            if e['stage']==31:
                state=result['states'][e['state']]
                if state['draw']!=e['key']:raise ValueError('draw/state mismatch')
                state_events[e['state']]+=1
            elif e['state']:raise ValueError('non-draw state')
            if e['stage']==29 and e['key']>=1024 and e['key'] not in copies:raise ValueError('unresolved copy event')
        for idx,f in result['frames'].items():
            if frame_events[idx]!=f['events']:raise ValueError('frame count mismatch')
        for key,n in seen.items():
            if key[1]=='game_draws':
                if n>timed[key]:raise ValueError('small draw exceeds timed calls')
            elif n!=timed[key]:raise ValueError('trace/timed count mismatch')
        if any(seen[key]!=n for key,n in timed.items() if key[1]!='game_draws'):raise ValueError('missing compute/transfer events')
        if sum(state_events.values())!=summary['calls']:raise ValueError('small draw count mismatch')
        for idx,r in result['states'].items():
            if state_events[idx]!=r['observed']:raise ValueError('per-state count mismatch')
            if r['method'] and r['method'] not in result['methods']:raise ValueError('unknown method')
            if set(r['viewportRows'])!=set(range(r['viewports'])) or set(r['scissorRows'])!=set(range(r['scissors'])):raise ValueError('missing raster bounds')
            if set(r['samplerRows'])!={s for s in range(16) if r['samplerMask']&(1<<s)}:raise ValueError('missing sampler')
            r['decodedViewports']=[struct.unpack('<6f',struct.pack('<6I',*r['viewportRows'][s])) for s in range(r['viewports'])]
            if not all(math.isfinite(v) for vp in r['decodedViewports'] for v in vp):raise ValueError('nonfinite viewport')
            r['methodName']=result['methods'].get(r['method'],'unscoped')
            # Cross-check shared output identity against the independent V84 key.
            d=draws[r['draw']]
            for kind,field in ((1,'rt'),(2,'ds')):
                bound=next((b['resource'] for b in r['bindings'] if b['kind']==kind and b['slot']==0),0)
                expected=result['identities'][d[field]]['resource'] if d[field] else 0
                if bound!=expected:raise ValueError('draw output identity mismatch')
    except (KeyError,ValueError,TypeError,OverflowError,struct.error) as ex:
        errors.append('Invalid post-draw inventory: '+str(ex))
    return dict(result, validInventory=not errors, invalidReasons=errors)


def report(input_log, backend_log, minimum=64):
    draws=draw_report(input_log,backend_log,minimum);copies=copy_report(input_log,backend_log,minimum)
    result=parse(input_log,backend_log,draws['draws'],copies['resources'],copies['copies'],draws['objects'])
    if not draws['validAttribution'] or not copies['validAttribution']:
        result['invalidReasons'].append('Invalid enclosing draw/copy attribution');result['validInventory']=False
    result.update(schema=1,limits=__doc__,drawCosts=draws,copyCosts=copies)
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=report(a.input.read_text(encoding='utf-8-sig'),a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(dict(validInventory=r['validInventory'],invalidReasons=r['invalidReasons'])))
    raise SystemExit(0 if r['validInventory'] else 1)
