#pragma once
// Independent, fixed-contract SDK evaluation for the analytic K/Balanced scene.
// NGX process/device initialization still comes from DlssUpscaler::Initialize.
// No compositor, motion shader, feature-key logic, staging, or wrapper Dispatch.
class DirectDlssProbe {
    NVSDK_NGX_Handle* handle=nullptr;
    NVSDK_NGX_Parameter* parameters=nullptr;
    ComPtr<ID3D11Texture2D> output, optionalMask;
    std::string optionalInput;
    unsigned evaluation=0;
public:
    DirectDlssProbe()=default;
    DirectDlssProbe(const DirectDlssProbe&)=delete;
    DirectDlssProbe& operator=(const DirectDlssProbe&)=delete;
    ~DirectDlssProbe(){if(handle)NVSDK_NGX_D3D11_ReleaseFeature(handle);if(parameters)NVSDK_NGX_D3D11_DestroyParameters(parameters);}
    void Create(ID3D11Device* device,ID3D11DeviceContext* ctx,unsigned w,unsigned h,unsigned ow,unsigned oh,bool highMotion=false,bool dynamicQuality=false,const std::string& inputProbe={}){
        optionalInput=inputProbe;
        Require(NVSDK_NGX_SUCCEED(NVSDK_NGX_D3D11_AllocateParameters(&parameters)),"Direct NGX parameters");
        parameters->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,NVSDK_NGX_DLSS_Hint_Render_Preset_K);
        parameters->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,NVSDK_NGX_DLSS_Hint_Render_Preset_K);
        NVSDK_NGX_DLSS_Create_Params create{};
        create.Feature.InWidth=w;create.Feature.InHeight=h;create.Feature.InTargetWidth=ow;create.Feature.InTargetHeight=oh;
        create.Feature.InPerfQualityValue=NVSDK_NGX_PerfQuality_Value_Balanced;
        if(dynamicQuality){
            NVSDK_NGX_Parameter* caps=nullptr;
            Require(NVSDK_NGX_SUCCEED(NVSDK_NGX_D3D11_GetCapabilityParameters(&caps)),"Direct capabilities");
            unsigned optimalW=0,optimalH=0,maxW=0,maxH=0,minW=0,minH=0;float sharp=0;
            auto status=NGX_DLSS_GET_OPTIMAL_SETTINGS(caps,ow,oh,NVSDK_NGX_PerfQuality_Value_MaxQuality,
                &optimalW,&optimalH,&maxW,&maxH,&minW,&minH,&sharp);
            NVSDK_NGX_D3D11_DestroyParameters(caps);
            Require(NVSDK_NGX_SUCCEED(status),"Quality optimal settings");
            std::cout<<"Dynamic Quality hint: create="<<optimalW<<'x'<<optimalH<<" range="<<minW<<'x'<<minH<<".."<<maxW<<'x'<<maxH<<" actual="<<w<<'x'<<h<<"\n";
            Require(w>=minW&&h>=minH&&w<=maxW&&h<=maxH,"Actual render size outside Quality dynamic range");
            create.Feature.InWidth=optimalW;create.Feature.InHeight=optimalH;
            create.Feature.InPerfQualityValue=NVSDK_NGX_PerfQuality_Value_MaxQuality;
        }
        create.InFeatureCreateFlags=(highMotion?0:NVSDK_NGX_DLSS_Feature_Flags_MVLowRes)|NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        Require(NVSDK_NGX_SUCCEED(NGX_D3D11_CREATE_DLSS_EXT(ctx,&handle,parameters,&create)),"Direct NGX feature");
        D3D11_TEXTURE2D_DESC desc{};desc.Width=ow;desc.Height=oh;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        Check(device->CreateTexture2D(&desc,nullptr,&output));
        if(!optionalInput.empty()) {
            desc.Width=w;desc.Height=h;desc.Format=DXGI_FORMAT_R8_UNORM;
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            std::vector<uint8_t> values(size_t(w)*h,255);
            D3D11_SUBRESOURCE_DATA data{values.data(),w,0};
            Check(device->CreateTexture2D(&desc,&data,&optionalMask));
        }
    }
    ID3D11Texture2D* Evaluate(ID3D11DeviceContext* ctx,ID3D11Texture2D* color,ID3D11Texture2D* depth,
        ID3D11Texture2D* motion,unsigned w,unsigned h,float jx,float jy,bool reset,float deltaTimeMs=13.889f,float mvScaleX=0,float mvScaleY=0){
        NVSDK_NGX_D3D11_DLSS_Eval_Params eval{};
        eval.Feature.pInColor=color;eval.Feature.pInOutput=output.Get();eval.pInDepth=depth;eval.pInMotionVectors=motion;
        eval.InJitterOffsetX=jx;eval.InJitterOffsetY=jy;eval.InReset=reset;
        eval.InMVScaleX=mvScaleX?mvScaleX:float(w);eval.InMVScaleY=mvScaleY?mvScaleY:float(h);eval.InPreExposure=eval.InExposureScale=1.f;
        eval.InFrameTimeDeltaInMsec=deltaTimeMs;eval.InRenderSubrectDimensions={w,h};
        // Test-only optional inputs listed in the SDK. Their presence in the
        // API does not establish support by K; compare real output to control.
        if(optionalInput=="animated")eval.pInAnimatedTextureMask=optionalMask.Get();
        if(optionalInput=="disocclusion") {
            eval.GBufferSurface.pInAttrib[NVSDK_NGX_GBUFFER_DISOCCL_MASK]=optionalMask.Get();
            parameters->Set(NVSDK_NGX_Parameter_GBuffer_DisocclusionMask,optionalMask.Get());
            parameters->Set(NVSDK_NGX_Parameter_DLSS_DisocclusionMask,optionalMask.Get());
        }
        if(optionalInput=="material") {
            std::vector<uint8_t> values(size_t(w)*h,(evaluation&1)?255:1);
            ctx->UpdateSubresource(optionalMask.Get(),0,nullptr,values.data(),w,0);
            eval.GBufferSurface.pInAttrib[NVSDK_NGX_GBUFFER_MATERIALID]=optionalMask.Get();
            eval.GBufferSurface.pInAttrib[NVSDK_NGX_GBUFFER_SHADINGMODELID]=optionalMask.Get();
        }
        Require(NVSDK_NGX_SUCCEED(NGX_D3D11_EVALUATE_DLSS_EXT(ctx,handle,parameters,&eval)),"Direct NGX evaluate");
        if(evaluation++==0) {
            char path[32768]{};
            HMODULE module=GetModuleHandleA("nvngx_dlss.dll");
            if(module&&GetModuleFileNameA(module,path,sizeof(path)))std::cout<<"Loaded DLSS module: "<<path<<"\n";
            else std::cout<<"Loaded DLSS module path unavailable\n";
        }
        return output.Get();
    }
};
