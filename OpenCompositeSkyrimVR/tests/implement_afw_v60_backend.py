from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
def edit(path,replacements):
    p=ROOT/path;s=p.read_text(encoding='utf-8-sig')
    for a,b in replacements:
        assert s.count(a)==1,(path,a[:100],s.count(a));s=s.replace(a,b)
    p.write_text(s,encoding='utf-8',newline='\r\n')
edit('OpenCompositeSkyrimVR/DrvOpenXR/XrBackend.cpp',[
('\tafwTrialGpuTimer.Reset();','\tafwTrialGpuTimer.Reset();\n\ts_runtimeTimer.Reset();'),
('\t\t\t// Initialize GPU timing queries before releasing the device', '''            if(oovr_global_configuration.AFWEnabled()&&oovr_global_configuration.EnableGpuTiming())
                OOVR_LOGF("AFW RuntimeGPU initialized=%u sampling=17 quotaPerEye=96 start=native_player end=before_overlays exclusive_stages=1 build=V60",unsigned(s_runtimeTimer.Init(dev)));
\t\t\t// Initialize GPU timing queries before releasing the device'''),
('s_frameTimingOwnership.Automatic((oovr_global_configuration.AFWNativeSceneDepth()', 's_frameTimingOwnership.Automatic(!s_runtimeTimer.Open()&&(oovr_global_configuration.AFWNativeSceneDepth()'),
('\tif(oovr_global_configuration.AFWRenderIsolation()&&isFirstEye)afwTrialGpuTimer.MarkRenderComplete();','\tif(oovr_global_configuration.AFWRenderIsolation()&&isFirstEye)afwTrialGpuTimer.MarkRenderComplete();\n\tif(isFirstEye)s_runtimeTimer.RenderEnd();'),
('\t\t\tif (context)\n\t\t\t\tcontext->Release();\n\n\t\t\tif (afwSubmitted)', '''            uint32_t runtimeSequence=0,runtimeEye=2;
            const bool runtimeIdentity=OCBridge_ReadAFWRenderControl(runtimeSequence,runtimeEye)&&runtimeEye==uint32_t(afwSourceEye);
            s_runtimeTimer.Submitted(runtimeSequence,runtimeEye,afwSubmitted&&runtimeIdentity);
\t\t\tif (context)
\t\t\t\tcontext->Release();

\t\t\tif (afwSubmitted)'''),
('\tafwTrialGpuTimer.EndFrame();\n\tif (gpuTimingInitialized', '\tafwTrialGpuTimer.EndFrame();\n\ts_runtimeTimer.End();\n\tif (gpuTimingInitialized'),
])
edit('OpenCompositeSkyrimVR/OpenOVR/Compositor/dx11compositor.cpp',[
('#include "RenderTargetBridgeControl.h"','#include "RenderTargetBridgeControl.h"\n#include "AFWRuntimeProfile.h"'),
('s_uiLayers.Before(context,sequence,depth,s_pBridge->isMenuOpen!=0)','s_uiLayers.Before(context,sequence,depth,s_pBridge->isMenuOpen!=0&&!afw_runtime::Open())'),
('bool OCBridge_CompositeAFWUI(ID3D11DeviceContext* context)\n{','bool OCBridge_CompositeAFWUI(ID3D11DeviceContext* context)\n{\n\tafw_runtime::Scope timing(afw_runtime::UI);'),
('s_uiLayers.UI(),s_pBridge->isMenuOpen!=0)','s_uiLayers.UI(),s_pBridge->isMenuOpen!=0&&!afw_runtime::Open())'),
('void OCBridge_SetAFWRenderControl(bool enabled, uint32_t renderEye, uint32_t menuRecovery)', '''bool OCBridge_ReadAFWRenderControl(uint32_t& sequence,uint32_t& eye)
{
    if(!s_pBridge||s_pBridge->status!=1||!s_pBridge->afwRenderSkipEnabled||s_pBridge->afwRenderEye>1||
        s_pBridge->isMainMenu||s_pBridge->isLoadingScreen)return false;
    sequence=s_pBridge->afwControlSequence;eye=s_pBridge->afwRenderEye;return true;
}
void OCBridge_SetAFWRenderControl(bool enabled, uint32_t renderEye, uint32_t menuRecovery)'''),
# Scope covers pre-cache preparation and masks, not just the CopyResource calls.
('\tif (g_aswProvider && g_aswProvider->IsReady()\n\t    && g_aswProvider->IsInjectionWanted() // auto-native: no injection → skip cache copies', '\tif (g_aswProvider && g_aswProvider->IsReady()\n\t    && g_aswProvider->IsInjectionWanted() // auto-native: no injection → skip cache copies'),
])
edit('OpenCompositeSkyrimVR/DrvOpenXR/ASWProvider.cpp',[
('#include "AFWHandTrailCapture.h"','#include "AFWHandTrailCapture.h"\n#include "../OpenOVR/Compositor/AFWRuntimeProfile.h"'),
('\tctx->CSSetShader(m_stereoScatterDepthCS, nullptr, 0);\n\tctx->Dispatch(groupsX, groupsY, 1);','\tctx->CSSetShader(m_stereoScatterDepthCS, nullptr, 0);\n\t{afw_runtime::Scope timing(afw_runtime::StereoDepth);ctx->Dispatch(groupsX, groupsY, 1);}'),
('\tctx->CSSetShader(m_stereoScatterColorCS, nullptr, 0);\n\tctx->Dispatch(groupsX, groupsY, 1);','\tctx->CSSetShader(m_stereoScatterColorCS, nullptr, 0);\n\t{afw_runtime::Scope timing(afw_runtime::StereoColor);ctx->Dispatch(groupsX, groupsY, 1);}'),
('\t\tctx->CSSetShader(m_stereoBodyDepthCS, nullptr, 0);\n\t\tctx->Dispatch(groupsX, groupsY, 1);','\t\tctx->CSSetShader(m_stereoBodyDepthCS, nullptr, 0);\n\t\t{afw_runtime::Scope timing(afw_runtime::BodyDepth);ctx->Dispatch(groupsX, groupsY, 1);}'),
('\t\tctx->CSSetShader(m_stereoBodyResolveCS, nullptr, 0);\n\t\tctx->Dispatch(groupsX, groupsY, 1);','\t\tctx->CSSetShader(m_stereoBodyResolveCS, nullptr, 0);\n\t\t{afw_runtime::Scope timing(afw_runtime::BodyResolve);ctx->Dispatch(groupsX, groupsY, 1);}'),
('const XrFovf& targetFov, bool temporalAFW, int nativeTargetSlot)\n{','const XrFovf& targetFov, bool temporalAFW, int nativeTargetSlot)\n{\n\tafw_runtime::Scope timing(temporalAFW?afw_runtime::TemporalEye:afw_runtime::CurrentEye);'),
('\tctx->Dispatch(groupsX, groupsY, 1);\n\n\t// Unbind to avoid hazards','\t{afw_runtime::Scope kernel(afw_runtime::HistoryKernel);ctx->Dispatch(groupsX, groupsY, 1);}\n\n\t// Unbind to avoid hazards'),
('\tif(nativeHands && cb.debugMode<.5f){','\tif(nativeHands && cb.debugMode<.5f){\n\t\tafw_runtime::Scope nativeTiming(afw_runtime::NativeHands);'),
('bool ASWProvider::SubmitWarpedOutput(ID3D11DeviceContext* ctx, bool submitDepth)\n{','bool ASWProvider::SubmitWarpedOutput(ID3D11DeviceContext* ctx, bool submitDepth)\n{\n\tafw_runtime::Scope timing(afw_runtime::Output);'),
])
