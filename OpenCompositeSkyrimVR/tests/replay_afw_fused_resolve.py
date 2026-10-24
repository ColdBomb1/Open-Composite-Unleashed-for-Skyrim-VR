"""Frozen V328 A/B; compare all output channels and time the changed component."""
import argparse,subprocess,statistics
import numpy as np
from prepare_afw_direct_edges import ART, INPUT, read, write

def main(timing=False):
    out=ART/'v329-direct-render-benchmark';m=read(out/'warp-programs.json');base=read(ART/'v328-direct-render-benchmark/warp-programs.json');records=[]
    for source in sorted((ART/'v325-direct-render-benchmark/recorded-appearance').glob('*/job.json')):
        if timing and source.parent.name!='reduced-4318-eye0':continue
        job=read(source);job.update(worldPrograms=m,benchmark=timing)
        job['frames'][0]['history'].update(referenceHistoryScatter=base['historyPrimaryWorld'][0],referenceCurrentScatter=base['historySecondaryWorld'][0],referenceHistoryGather=base['historyPrimaryWorld'][1],referenceCurrentGather=base['historySecondaryWorld'][1],referenceMaterialMotion=base['materialMotion'],geometryComparison=False,measureTiming=timing,profileStages=timing)
        dest=out/('fused-cost' if timing else 'fused-replay')/source.parent.name;dest.mkdir(parents=True,exist_ok=True);write(dest/'job.json',job)
        with (dest/'run.log').open('w') as log:
            subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWaterTests.exe'),'hardware',str(dest/'job.json'),str(dest)],check=True,stdout=log,stderr=subprocess.STDOUT)
        result=read(dest/'result.json');r=result['frames'][0]
        a=np.fromfile(dest/'reference.bin',dtype=np.uint8).reshape(-1,4).astype(np.int16)
        b=np.fromfile(dest/'candidate.bin',dtype=np.uint8).reshape(-1,4).astype(np.int16)
        delta=np.abs(a-b);r['maxColorDifferenceCodes']=int(delta[:,:3].max());r['meanColorDifferenceCodes']=float(delta[:,:3].mean())
        assert r['maxColorDifferenceCodes']<=1 and r['depthExact'] and r['ownershipExact'] and r['confidenceExact']
        records.append(dict(capture=source.parent.name,debugWarnings=result['debugWarnings'],**r));write(out/('fused-cost.json' if timing else 'fused-replay.json'),records)
        print(source.parent.name,'changed',r['changedPixels'],'depth exact',r['depthExact'],'ownership exact',r['ownershipExact'],flush=True)
        if timing:print([(t['candidate'],t['timing']['medianMs']) for t in r['timing']],flush=True)

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('--timing',action='store_true');main(p.parse_args().timing)
