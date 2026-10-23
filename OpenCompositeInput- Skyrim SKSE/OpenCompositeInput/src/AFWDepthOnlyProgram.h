#pragma once
#include "AFWCompactShaderBank.h"

namespace afw_compact_shader {
// This checks the ABI of an offline source-derived depth slice, not semantic
// equivalence. Equivalence still needs hardware depth/coverage comparisons.
inline bool DepthOnlyCompatible(std::span<const uint8_t> original,std::span<const uint8_t> slice){
    Ptr<ID3D11ShaderReflection> a,b;
    if(!Reflection(original,Stage::Pixel,a)||!Reflection(slice,Stage::Pixel,b)||!Compatible(a.Get(),b.Get()))return false;
    D3D11_SHADER_DESC ad{},bd{};if(FAILED(a->GetDesc(&ad))||FAILED(b->GetDesc(&bd)))return false;
    auto allowed=[](ID3D11ShaderReflection* r,UINT count){
        for(UINT i=0;i<count;++i){D3D11_SHADER_INPUT_BIND_DESC d{};if(FAILED(r->GetResourceBindingDesc(i,&d)))return false;
            if(d.Type!=D3D_SIT_CBUFFER&&d.Type!=D3D_SIT_TBUFFER&&d.Type!=D3D_SIT_TEXTURE&&
               d.Type!=D3D_SIT_SAMPLER&&d.Type!=D3D_SIT_STRUCTURED&&d.Type!=D3D_SIT_BYTEADDRESS)return false;
        }return true;
    };
    if(!allowed(a.Get(),ad.BoundResources)||!allowed(b.Get(),bd.BoundResources))return false;
    UINT originalDepth=0,sliceDepth=0;
    for(UINT i=0;i<ad.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC d{};
        if(FAILED(a->GetOutputParameterDesc(i,&d)))return false;
        if(d.SystemValueType==D3D_NAME_DEPTH)++originalDepth;
        else if(d.SystemValueType!=D3D_NAME_TARGET)return false;
    }
    for(UINT i=0;i<bd.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC d{};
        if(FAILED(b->GetOutputParameterDesc(i,&d))||d.SystemValueType!=D3D_NAME_DEPTH||d.ComponentType!=D3D_REGISTER_COMPONENT_FLOAT32||d.Mask!=1)return false;
        ++sliceDepth;
    }
    if(originalDepth!=sliceDepth||sliceDepth>1)return false;
    for(UINT i=0;i<bd.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC d{};
        if(FAILED(b->GetInputParameterDesc(i,&d)))return false;bool found=false;
        for(UINT j=0;j<ad.InputParameters;++j){D3D11_SIGNATURE_PARAMETER_DESC n{};
            if(FAILED(a->GetInputParameterDesc(j,&n)))return false;
            if(!_stricmp(d.SemanticName,n.SemanticName)&&d.SemanticIndex==n.SemanticIndex&&
                d.SystemValueType==n.SystemValueType&&d.ComponentType==n.ComponentType&&(d.Mask&n.Mask)==d.Mask)found=true;
        }if(!found)return false;
    }return true;
}
}
