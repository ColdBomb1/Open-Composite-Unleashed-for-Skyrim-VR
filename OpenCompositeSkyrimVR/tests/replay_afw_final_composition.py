"""Check final-pass fusion on saved scenes and synthetic partial workgroups."""
import argparse
import statistics
import subprocess
from prepare_afw_direct_edges import ART, INPUT, read, write


def main(timing=False, synthetic=False):
    out=ART/'v333-direct-render-benchmark'
    manifest=read(out/'warp-programs.json')
    jobs=[]
    if synthetic:
        for device in ('hardware', 'warp'):
            for w,h in ((2,3),(7,9),(32,32),(97,53),(258,131)):
                jobs.append((f'{device}-{w}x{h}',device,dict(width=w,height=h)))
    else:
        for path in sorted((ART/'v330-direct-render-benchmark/background-replay').glob('*/job.json')):
            if timing and not path.parent.name.startswith('reduced-'):
                continue
            jobs.append((path.parent.name,'hardware',read(path)))
    assert jobs
    results=[]
    for name,device,job in jobs:
        folder=out/('final-synthetic' if synthetic else 'final-cost' if timing else 'final-replay')/name
        folder.mkdir(parents=True,exist_ok=True)
        job.update(finalCompositionCost=True,compositionCost=False,candidatePrograms=manifest,benchmark=timing,debug=not timing)
        write(folder/'job.json',job)
        with (folder/'run.log').open('w') as log:
            subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedCost.exe'),device,str(folder/'job.json'),str(folder/'result.json')],
                           check=True,stdout=log,stderr=subprocess.STDOUT)
        result=read(folder/'result.json')
        assert result['passed'] and not result['debugWarnings']
        for row in result['results']:
            assert row['maxDifference']<=1 and row['partnerUntouched']
            if not synthetic:
                # Explicit UNORM conversion can differ from the device's typed
                # store rounding by one code; bound both magnitude and extent.
                assert row['meanCodeDifference']<.005
            if timing:
                row['referenceMs']=statistics.mean(x['timing']['medianMs'] for x in row['timing'] if not x['candidate'])
                row['candidateMs']=statistics.mean(x['timing']['medianMs'] for x in row['timing'] if x['candidate'])
                row['savedMs']=row['referenceMs']-row['candidateMs']
        results.append(dict(capture=name,device=device,**result))
        write(out/('final-synthetic.json' if synthetic else 'final-cost.json' if timing else 'final-replay.json'),results)
        print(name,[(x['changedComponents'],x['maxDifference'],x.get('savedMs')) for x in result['results']],flush=True)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--timing',action='store_true');parser.add_argument('--synthetic',action='store_true')
    args=parser.parse_args();main(args.timing,args.synthetic)
