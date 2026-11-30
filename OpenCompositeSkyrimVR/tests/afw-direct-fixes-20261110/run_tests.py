from pathlib import Path
import subprocess,json,time,hashlib
root=Path.cwd();out=root/'build-foveated/afw-direct-fixes-20261110';old=root/'build-foveated/afw-direct-gameplay-20261110';exe=root/'build-foveated-input/Release'
tests=[]
for device in ['hardware','warp']:
 tests += [('regression-'+device,[exe/'OCUAFWDirectStereoRegressionTests.exe',device,out/'warp-programs.json',root/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye',out/('regression-'+device+'.json')])]
 for name,program,manifest,mode in [('draw','Draw',None,None),('runtime','Runtime',old/'direct-programs.json',None),('continuous','Warp',out/'warp-programs.json','continuous'),('legacy','Warp',old/'warp-programs.json',None)]:
  args=[exe/('OCUAFWDirectStereo'+program+'Tests.exe'),device]
  if manifest:args.append(manifest)
  args.append(out/(name+'-'+device+'.json'))
  if mode:args.append(mode)
  tests.append((name+'-'+device,args))
results=[]
for name,args in tests:
 start=time.monotonic()
 with (out/(name+'.log')).open('w') as f:r=subprocess.run(list(map(str,args)),stdout=f,stderr=subprocess.STDOUT)
 row=dict(test=name,exitCode=r.returncode,seconds=time.monotonic()-start,command=list(map(str,args)),binarySHA256=hashlib.sha256(args[0].read_bytes()).hexdigest())
 results.append(row);(out/'tests.json').write_text(json.dumps(results,indent=2));print(name,r.returncode,round(row['seconds'],2),flush=True)
 if r.returncode:
  print((out/(name+'.log')).read_text()[-3000:],flush=True);raise SystemExit(r.returncode)
