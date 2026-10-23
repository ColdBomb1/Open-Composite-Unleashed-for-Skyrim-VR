"""Validate omission of complete per-eye shadow routines, not reduced work estimates."""
from afw_engine_eye_report import fields


def shadow_validation(log, trace=False, frames=None, attempt=None):
    if 'AFW ShadowEye V1 requested=1' not in log:
        return None
    errors=[]
    if 'AFW ShadowEye V1 requested=1 ready=true' not in log:
        errors.append('ShadowEye engine hook not ready')
    if 'AFW DeferredEye policy lost' in log or 'AFW DeferredEye installation failed' in log:
        errors.append('ShadowEye shared policy failed')
    current=log if trace else log.rsplit('AFW EngineEye profile restart ',1)[-1]
    rows=[fields(line) for line in current.splitlines() if 'AFW ShadowEye sample ' in line]
    rows=[r for r in rows if r.get('trace')==str(trace).lower() and int(r['phase'])<4
          and (attempt is None or int(r.get('attempt',-1))==attempt)]
    if frames is not None:
        rows=[r for r in rows if int(r['seq']) in frames]
        for seq,f in frames.items():
            receipt=[r for r in rows if int(r['seq'])==seq]
            if len(receipt)!=1 or any(int(receipt[0][k])!=int(f[k]) for k in ('eye','phase')):
                errors.append('ShadowEye diagnostic receipt missing, duplicated, or mismatched')
    groups={}
    for phase in range(4):
        for eye in range(2):
            group=[r for r in rows if int(r['phase'])==phase and int(r['eye'])==eye]
            positive=[r for r in group if int(r['qualified'])==2]
            name=f'{phase}/{eye}'
            if len(positive)<(3 if trace else 6):
                errors.append(f'ShadowEye phase/eye {name}: insufficient complete eye pairs')
            for r in group:
                candidate=phase in (1,2)
                q=int(r['qualified'])
                if (r['ready']!='true' or int(r['taggedCS'])<2 or r.get('candidate')!=str(candidate).lower()
                    or int(r['rejected']) or int(r['syncFallback']) or int(r['seen'])!=q
                    or q not in (0,2) or int(r['left'])!=q//2 or int(r['right'])!=q//2
                    or int(r['skipped'])!=(q//2 if candidate else 0)):
                    errors.append(f'ShadowEye phase/eye {name}: routine skip not qualified')
            groups[name]={'pairs':len(positive),'skippedRoutines':sum(int(r['skipped']) for r in group)}
    return {'valid':not errors,'invalidReasons':sorted(set(errors)),'groups':groups,
            'limits':'Exact installed DLL and raymarch variants only. Complete unused-eye setup/dispatch routine omitted; clear and selected-eye shader remain native. Live stereo sync, unsupported bytecode, foveation or resolution domain retain both routines. Combined candidate benchmark, not isolated incremental savings.'}
