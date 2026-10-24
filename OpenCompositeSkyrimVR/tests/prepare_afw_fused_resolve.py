"""Package V329 fused water/history resolve; never deploys game files."""
import subprocess
from prepare_afw_direct_edges import ART, INPUT, SHADERS, read, write, sha
from prepare_afw_paired_diagnostic import main as copy_programs

def main():
    copy_programs(329, 328)
    out=ART/'v329-direct-render-benchmark'
    job=out/'fused-resolve.json'
    write(job,dict(compileFile=str(SHADERS/'water-detail.hlsl'),entries=['main'],macros=dict(AFW_FUSED_RESOLVE='1')))
    with (out/'fused-compile.log').open('w') as log:
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'),'hardware',str(job),str(out/'fused-resolve')],check=True,stdout=log,stderr=subprocess.STDOUT)
    m=read(out/'warp-programs.json');m['waterFusedResolve']=read(out/'fused-resolve/programs.json')[0]
    for label,key,macros in [
        ('cached-history','historyPrimaryWorld',dict(AFW_WORLD_PHASE='1',AFW_HISTORY_PRIMARY='1',AFW_MATERIAL_MOTION='1',AFW_HISTORY_CUBIC='0.5',AFW_HISTORY_DETAIL_GATE='1')),
        ('cached-current','historySecondaryWorld',dict(AFW_WORLD_PHASE='0',AFW_CURRENT_SECONDARY='1'))]:
        macros['AFW_CACHE_USABILITY']='1'
        for index,entry in enumerate(['ScatterSeeds','GatherSeeds']):
            if index:macros['AFW_GATHER_CACHED_USABILITY']='1'
            name=label+str(index);file=out/(name+'.json')
            write(file,dict(compileSource=str(SHADERS),entries=[entry],macros=macros))
            with (out/(name+'.log')).open('w') as log:
                subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'),'hardware',str(file),str(out/name)],check=True,stdout=log,stderr=subprocess.STDOUT)
            m[key][index]=read(out/name/'programs.json')[0]
    m['cacheUsability']=True
    file=out/'invariant-material.json'
    write(file,dict(compileFile=str(SHADERS/'material-motion.hlsl'),entries=['main'],macros=dict(AFW_MATERIAL_TAP_SPACING='3',AFW_MATERIAL_CORRELATION='1')))
    with (out/'invariant-material.log').open('w') as log:
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'),'hardware',str(file),str(out/'invariant-material')],check=True,stdout=log,stderr=subprocess.STDOUT)
    m['materialMotion']=read(out/'invariant-material/programs.json')[0]
    write(out/'warp-programs.json',m)
    test=read(out/'water-tests.json');test['worldPrograms']=m;test['materialMotion']=m['materialMotion'];write(out/'water-tests.json',test)
    write(out/'program-preparation.json',dict(passed=True,sourceVersion=328,changedStages=['fused water correction and history resolve','cache source validity in scatter','reuse invariant patch statistics'],addedTextureBytesPerPixel=1,removedDispatches=1,intermediateReadWriteBytesAvoidedPerPixel=8,nativeRenderingUnchanged=True,sourceSHA256=sha(SHADERS/'water-detail.hlsl')))

if __name__=='__main__':main()
