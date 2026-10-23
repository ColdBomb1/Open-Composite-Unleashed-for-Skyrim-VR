#pragma once
#include "AFWCompactRasterPass.h"

namespace afw_compact_raster {
// Image-space draws already contain one screen quad, not one instance per eye.
// Preserve its IA geometry and passthrough VS; change only the destination
// extent and the registered PS camera/dimension domain. No instance halving.
class FullscreenPass {
    afw_compact_shared::ShaderLease pixel_;
    GeometryLease geometry_;
    afw_compact_shader::Ptr<ID3D11VertexShader> vertex_;
    afw_compact_shader::Ptr<ID3D11InputLayout> layout_;
public:
    bool Prepare(afw_compact_shader::Bank& bank,ID3D11Device* device,ID3D11VertexShader* vs,ID3D11PixelShader* ps,
        ID3D11InputLayout* layout,std::span<const D3D11_INPUT_ELEMENT_DESC> elements,
        std::span<const uint8_t> originalVS,std::span<const uint8_t> originalPS,
        const std::array<afw_compact_shader::Code,2>& pixel,UINT pixelUploadBytes){
        if(vertex_||!vs||!layout||elements.size()!=2)return false;
        const auto& p=elements[0];const auto& uv=elements[1];
        if(strcmp(p.SemanticName,"POSITION")||p.SemanticIndex||p.Format!=DXGI_FORMAT_R32G32B32A32_FLOAT||
            p.InputSlot||p.AlignedByteOffset||p.InputSlotClass!=D3D11_INPUT_PER_VERTEX_DATA||p.InstanceDataStepRate||
            strcmp(uv.SemanticName,"TEXCOORD")||uv.SemanticIndex||uv.Format!=DXGI_FORMAT_R16G16_FLOAT||
            uv.InputSlot||uv.AlignedByteOffset!=16||uv.InputSlotClass!=D3D11_INPUT_PER_VERTEX_DATA||uv.InstanceDataStepRate)return false;
        // Both reviewed native shaders copy position.xyz, set w=1 and copy
        // UV unchanged. The second is the engine's stripped UI-copy shader.
        // Neither contains stereo placement, camera state or constant reads.
        afw_compact_shader::Digest hash{};
        if(!afw_compact_shader::Hash(originalVS,hash))return false;
        const auto identity=afw_compact_shader::Hex(hash);
        if(identity!="390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30"&&
           identity!="6a98eaf84e45d6caff2dea483e2d4f588b3dcdc4ed71afe674f90d6130437a47")return false;
        if(!pixel_.Prepare(bank,device,ps,afw_compact_shader::Stage::Pixel,originalPS,pixel[0],pixel[1],pixelUploadBytes))return false;
        vertex_=vs;layout_=layout;return true;
    }
    bool Begin(ID3D11DeviceContext* c,afw_compact_shader::Bank& bank,const afw_compact_work::Frame& frame,
        ID3D11ShaderResourceView* root,NativeExtent native,const afw_compact_shared::Upload& upload,
        NativeExtent passExtent={},bool preserveNativeGrid=false){
        if(!vertex_||!c)return false;
        afw_compact_shader::Ptr<ID3D11VertexShader> vs;UINT classes=0;c->VSGetShader(&vs,nullptr,&classes);
        afw_compact_shader::Ptr<ID3D11InputLayout> layout;c->IAGetInputLayout(&layout);
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
        afw_compact_shader::Ptr<ID3D11Buffer> vb,ib;UINT stride=0,offset=0,indexOffset=0;DXGI_FORMAT format{};
        c->IAGetVertexBuffers(0,1,&vb,&stride,&offset);c->IAGetIndexBuffer(&ib,&format,&indexOffset);
        if(vs!=vertex_||classes||layout!=layout_||topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST||
            !vb||stride!=20||offset||!ib||format!=DXGI_FORMAT_R16_UINT||indexOffset)return false;
        afw_compact_work::Extent extent;
        if(!passExtent.width)passExtent=native;
        if(!geometry_.Begin(c,frame,passExtent,extent))return false;
        if(preserveNativeGrid){
            if(extent.width!=(passExtent.width+1)/2||extent.height!=passExtent.height){geometry_.End();return false;}
            D3D11_VIEWPORT viewport{};UINT n=1;c->RSGetViewports(&n,&viewport);
            viewport.TopLeftX=-float(frame.physicalEye*(passExtent.width/2));viewport.Width=float(passExtent.width);
            c->RSSetViewports(1,&viewport);
        }
        if(!pixel_.Begin(c,bank,frame,root,{native.width,native.height},upload)){geometry_.End();return false;}
        return true;
    }
    void End(){pixel_.End();geometry_.End();}
    ~FullscreenPass(){End();}
};
}
