from pathlib import Path
root=Path(__file__).resolve().parents[1]
p=root/'DrvOpenXR/ASWProvider.cpp'
s=p.read_text(encoding='utf-8')
def replace(old,new):
    global s
    assert s.count(old)==1,(old[:100],s.count(old))
    s=s.replace(old,new)
replace('void WriteNativeWorld(uint3 tid, float2 uv)', 'bool WriteNativeWorld(uint3 tid, float2 uv)')
replace('warpedDepthOutput[tid.xy]=nativeHandsDepth[tid.xy];\n    return;', 'warpedDepthOutput[tid.xy]=nativeHandsDepth[tid.xy];\n    return valid;')
fused=(root/'tests/fixtures/stereo-gather/fused-demand.hlsl').read_text()
fused=fused[fused.index('RWTexture2D'):]
replace('[numthreads(8,16,1)]\nvoid CSNativeWorld(uint3 tid', fused+'\n[numthreads(8,16,1)]\nvoid CSNativeWorld(uint3 tid')
replace('[numthreads(8,16,1)]\nvoid CSDepth(uint3 tid : SV_DispatchThreadID)', 'void OriginalDepth(uint3 tid : SV_DispatchThreadID)')
tiled=(root/'tests/fixtures/stereo-gather/tiled-repair.hlsl').read_text()
tiled=tiled[tiled.index('bool SourceGroupNeedsRepair'):tiled.index('[numthreads(8,16,1)]')]
tiled=tiled.replace('DEMAND_WIDTH','8')
tiled=tiled.replace('    [loop]for(uint y=begin.y;', '    // Large/ill-conditioned bounds cannot save useful work; retain the dense source group.\n    if((end.x-begin.x+1)*(end.y-begin.y+1)>64)return true;\n    [loop]for(uint y=begin.y;')
queue=(root/'tests/fixtures/stereo-gather/queued-repair.hlsl').read_text()
queue=queue[queue.index('AppendStructuredBuffer'):]
replace('[numthreads(8,16,1)]\nvoid CSColor(', '''[numthreads(8,16,1)]
void CSDepth(uint3 tid : SV_DispatchThreadID) { OriginalDepth(tid); }

// Exact conservative source-frustum culling against unresolved target tiles.
// The retained groups still execute OriginalDepth and its original atomic winners.
Texture2D<uint> repairDemand : register(t10);
'''+tiled+queue+'\n[numthreads(8,16,1)]\nvoid CSColor(')
replace('\tcompiled=nullptr;errors=nullptr;\n\thr=D3DCompile(s_warpShaderHLSL,strlen(s_warpShaderHLSL),"AFWNativeHands"', '''\t// Optional acceleration: any shader/resource failure leaves dense repair available.
    compiled=nullptr;errors=nullptr;
    hr=D3DCompile(s_warpShaderHLSL,strlen(s_warpShaderHLSL),"AFWRepairDemand",nullptr,nullptr,
        "CSNativeWorldDemand","cs_5_0",flags,0,&compiled,&errors);
    if(errors)errors->Release();
    if(SUCCEEDED(hr)){device->CreateComputeShader(compiled->GetBufferPointer(),compiled->GetBufferSize(),nullptr,&m_nativeWorldDemandCS);compiled->Release();}

\tcompiled=nullptr;errors=nullptr;
\thr=D3DCompile(s_warpShaderHLSL,strlen(s_warpShaderHLSL),"AFWNativeHands"''')
replace('\tcompiled = nullptr;\n\terrors = nullptr;\n\thr = D3DCompile(s_afwCaptureAtlasShaderHLSL,', '''    compileStereoEntry("CSBuildRepairQueue", &m_buildRepairQueueCS);
    compileStereoEntry("CSQueuedDepth", &m_queuedDepthCS);
\tcompiled = nullptr;
\terrors = nullptr;
\thr = D3DCompile(s_afwCaptureAtlasShaderHLSL,''')
replace('\tOOVR_LOG("AFW: loaded 8 build-precompiled shaders; no runtime HLSL compilation for core warp");', '''    create(afw_precompiled::repair_demand, &m_nativeWorldDemandCS, "repair demand");
    create(afw_precompiled::repair_queue, &m_buildRepairQueueCS, "repair queue");
    create(afw_precompiled::queued_depth, &m_queuedDepthCS, "queued depth");
    OOVR_LOGF("AFW V90: loaded build-precompiled shaders; repair queue available=%u; no runtime HLSL compilation",
        unsigned(m_nativeWorldDemandCS && m_buildRepairQueueCS && m_queuedDepthCS));''')
replace('void ASWProvider::ReleaseStagingTextures()\n{','void ASWProvider::ReleaseStagingTextures()\n{\n    m_repairQueue.Reset();')
replace('    const WarpConstants& warpConstants)\n{','    const WarpConstants& warpConstants, bool repairDemandReady)\n{')
old='\tctx->CSSetShader(m_stereoScatterDepthCS, nullptr, 0);\n\t{afw_runtime::Scope timing(afw_runtime::StereoDepth);ctx->Dispatch(groupsX, groupsY, 1);}'
replace(old,'''    // The queue is valid only for this frame's fused native-world output and
    // standard depth domain. Diagnostics preserve the complete ownership map.
    bool queued=repairDemandReady && !recordOwnership && stereo.debugMode>.5f
        && stereo.nearZ>=.001f && stereo.farZ>stereo.nearZ
        && std::isfinite(stereo.farZ) && stereo.depthScale>0 && std::isfinite(stereo.depthScale);
    for(float v:stereo.poseDeltaMatrix)queued=queued && std::isfinite(v);
    const float fovs[]{stereo.sourceFovTanLeft,stereo.sourceFovTanRight,stereo.sourceFovTanUp,stereo.sourceFovTanDown,
        stereo.targetFovTanLeft,stereo.targetFovTanRight,stereo.targetFovTanUp,stereo.targetFovTanDown};
    for(float v:fovs)queued=queued && std::isfinite(v);
    queued=queued && fabsf(stereo.targetFovTanRight-stereo.targetFovTanLeft)>.001f
        && fabsf(stereo.targetFovTanDown-stereo.targetFovTanUp)>.001f;
    {afw_runtime::Scope timing(afw_runtime::StereoDepth);
        if(queued)m_repairQueue.Dispatch(ctx,m_buildRepairQueueCS,m_queuedDepthCS);
        else {ctx->CSSetShader(m_stereoScatterDepthCS,nullptr,0);ctx->Dispatch(groupsX,groupsY,1);}}
    static uint32_t queueLogs=0;
    if(++queueLogs<=4 || queueLogs%600==0)
        OOVR_LOGF("AFW RepairQueue V90 eye=%d active=%u groups=%u; exact conservative repair",outputEye,unsigned(queued),groupsX*groupsY);''')
replace('\tctx->CSSetShader(nativeWorld ? m_nativeWorldCS : m_warpCS, nullptr, 0);', '''    const bool repairDemandReady=nativeWorld && stereoAvailable && nativeHands
        && !oovr_global_configuration.ASWCaptureEnabled()
        && m_depthWidth==m_eyeWidth && m_depthHeight==m_eyeHeight
        && m_nativeWorldDemandCS && m_buildRepairQueueCS && m_queuedDepthCS
        && m_repairQueue.Prepare(m_device,m_eyeWidth,m_eyeHeight);
    ctx->CSSetShader(repairDemandReady?m_nativeWorldDemandCS:nativeWorld?m_nativeWorldCS:m_warpCS,nullptr,0);''')
replace('\t{afw_runtime::Scope kernel(afw_runtime::HistoryKernel);ctx->Dispatch(groupsX, groupsY, 1);}', '''    if(repairDemandReady){auto* demand=m_repairQueue.DemandUAV();ctx->CSSetUnorderedAccessViews(4,1,&demand,nullptr);}
\t{afw_runtime::Scope kernel(afw_runtime::HistoryKernel);ctx->Dispatch(groupsX, groupsY, 1);}
    if(repairDemandReady){ID3D11UnorderedAccessView* empty=nullptr;ctx->CSSetUnorderedAccessViews(4,1,&empty,nullptr);}''')
replace('\t\t        cb);','\t\t        cb, repairDemandReady);')
replace('\tif (m_nativeWorldCS) { m_nativeWorldCS->Release(); m_nativeWorldCS = nullptr; }', '''\tif (m_nativeWorldCS) { m_nativeWorldCS->Release(); m_nativeWorldCS = nullptr; }
    if(m_nativeWorldDemandCS){m_nativeWorldDemandCS->Release();m_nativeWorldDemandCS=nullptr;}
    if(m_buildRepairQueueCS){m_buildRepairQueueCS->Release();m_buildRepairQueueCS=nullptr;}
    if(m_queuedDepthCS){m_queuedDepthCS->Release();m_queuedDepthCS=nullptr;}''')
p.write_text(s,encoding='utf-8')
p=root/'DrvOpenXR/ASWProvider.h';s=p.read_text(encoding='utf-8')
replace('#include <filesystem>', '#include <filesystem>\n#include "AFWRepairQueue.h"')
replace('const WarpConstants& warpConstants);','const WarpConstants& warpConstants, bool repairDemandReady);')
replace('ID3D11ComputeShader* m_nativeWorldCS = nullptr;', '''ID3D11ComputeShader* m_nativeWorldCS = nullptr;
    ID3D11ComputeShader* m_nativeWorldDemandCS = nullptr;
    ID3D11ComputeShader* m_buildRepairQueueCS = nullptr;
    ID3D11ComputeShader* m_queuedDepthCS = nullptr;
    afw_repair::Queue m_repairQueue;''')
p.write_text(s,encoding='utf-8')
new=[('s_warpShaderHLSL','CSNativeWorldDemand','repair_demand'),('s_stereoScatterShaderHLSL','CSBuildRepairQueue','repair_queue'),('s_stereoScatterShaderHLSL','CSQueuedDepth','queued_depth')]
p=root/'scripts/precompile_afw.py';s=p.read_text();s=s.replace('the eight embedded','the embedded')
replace('ENTRIES = (','ENTRIES = (\n'+''.join('    '+repr(row)+',\n' for row in new))
p.write_text(s)
p=root/'tests/AFWPrecompiledTests.cpp';s=p.read_text();s=s.replace('PASS 8 byte-identical','PASS 11 byte-identical')
replace('const Entry entries[]{','const Entry entries[]{\n'+''.join('        {"%s","%s",afw_precompiled::%s,sizeof(afw_precompiled::%s)},\n'%(a,b,c,c) for a,b,c in new))
p.write_text(s)
p=root/'tests/test_precompile_afw.py';s=p.read_text()
for a,b in [('(8,0)','(11,0)'),('(0,8)','(0,11)'),('(3,5)','(4,7)'),('(1,7)','(1,10)')]:s=s.replace(a,b)
p.write_text(s)
print('Integrated exact GPU repair queue; runtime binary unchanged')
