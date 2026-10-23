// Offline Journal proof: original shaders/geometry, then one isolated eye.
// No world, native partner depth or assembled UI texture is loaded by this tool.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <bcrypt.h>
#include <wrl/client.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <vector>
#include <stdexcept>
#include <cstring>
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;
void Require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void HR(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("D3D failure: " + std::to_string(uint32_t(hr))); }
Bytes Read(const fs::path& path) {
    std::ifstream f(path, std::ios::binary); Require(bool(f), path.string().c_str());
    return Bytes(std::istreambuf_iterator<char>(f), {});
}
std::string Hash(const Bytes& data) {
    std::array<unsigned char,32> digest{};
    Require(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,const_cast<PUCHAR>(data.data()),ULONG(data.size()),digest.data(),ULONG(digest.size()))>=0,"SHA256 failed");
    std::string result;for(auto c:digest){result+="0123456789abcdef"[c>>4];result+="0123456789abcdef"[c&15];}return result;
}
UINT Word(const Bytes& data,size_t offset) {
    Require(offset+4<=data.size(),"short constant buffer");UINT value;std::memcpy(&value,data.data()+offset,4);return value;
}
struct Metadata {
    std::map<std::string, std::string> data;
    explicit Metadata(const fs::path& path) {
        std::ifstream f(path); Require(bool(f), "metadata missing");
        std::string line; while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto pos = line.find('='); if (pos != std::string::npos) data[line.substr(0,pos)] = line.substr(pos+1);
        }
    }
    std::vector<double> Values(std::string key, bool draw = true) const {
        if (draw) key = "final-draw1" + key;
        auto s = data.at(key); for (auto& c : s) if (c == ',' || c == ';') c = ' ';
        std::istringstream in(s); std::vector<double> result; double value;
        while (in >> value) result.push_back(value); return result;
    }
};
ComPtr<ID3D11Buffer> Buffer(ID3D11Device* dev, const Bytes& data, UINT flags) {
    D3D11_BUFFER_DESC d{}; d.ByteWidth = UINT(data.size()); d.BindFlags = flags;
    D3D11_SUBRESOURCE_DATA s{data.data(),0,0}; ComPtr<ID3D11Buffer> result;
    HR(dev->CreateBuffer(&d,&s,&result)); return result;
}
struct Surface {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> rtv;
    Surface(ID3D11Device* dev, UINT w, UINT h) {
        D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.BindFlags=D3D11_BIND_RENDER_TARGET;
        HR(dev->CreateTexture2D(&d,nullptr,&texture));HR(dev->CreateRenderTargetView(texture.Get(),nullptr,&rtv));
    }
};
void Save(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* image, const fs::path& file) {
    D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> stage;HR(dev->CreateTexture2D(&d,nullptr,&stage));ctx->CopyResource(stage.Get(),image);
    D3D11_MAPPED_SUBRESOURCE map{};HR(ctx->Map(stage.Get(),0,D3D11_MAP_READ,0,&map));
    std::ofstream f(file,std::ios::binary);
    for(UINT y=0;y<d.Height;++y)f.write(static_cast<const char*>(map.pData)+size_t(y)*map.RowPitch,size_t(d.Width)*4);
    ctx->Unmap(stage.Get(),0);Require(bool(f),"write failed");
}
struct Element { char semantic[64]; UINT index,format,slot,offset,kind,step; };
static_assert(sizeof(Element)==88);
struct Replay {
    ID3D11Device* dev; ID3D11DeviceContext* ctx; fs::path root; Metadata meta;
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout; ComPtr<ID3D11Buffer> vb,ib;
    std::array<Bytes,14> vertexData,pixelData;
    std::array<ComPtr<ID3D11Buffer>,14> vertexCB,pixelCB;
    ComPtr<ID3D11ShaderResourceView> source,poison;
    ComPtr<ID3D11SamplerState> sampler; ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth; ComPtr<ID3D11BlendState> blend;
    UINT width,height;
    Replay(ID3D11Device* d,ID3D11DeviceContext* c,const fs::path& p):dev(d),ctx(c),root(p),meta(p/"metadata.txt") {
        Metadata audit(root/"audited-journal-v98.txt");Require(audit.data.at("inactive")=="t4,s4,t76,t77","unaudited shader branch contract");
        const auto sz=meta.Values("assembled-ui-full_layout",false);width=UINT(sz[0]);height=UINT(sz[1]);
        Require(width%2==0 && width<16384 && height<16384,"bad dimensions");
        const auto v=Read(root/"vs-bytecode.bin"),s=Read(root/"ps-bytecode.bin");
        Require(Hash(v)=="d73502ad118c3187fc70c603be4047566c30113dff71ee3d711a5d43a2db657d" &&
            Hash(s)=="a8d064f5f45aee1f8366327329cb62b72472279e67d3385115869806b773f309","shader branch audit changed");
        HR(dev->CreateVertexShader(v.data(),v.size(),nullptr,&vs));HR(dev->CreatePixelShader(s.data(),s.size(),nullptr,&ps));
        const auto e=Read(root/"layout-elements.bin");Require(e.size()%sizeof(Element)==0,"layout size");
        std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
        for(size_t i=0;i<e.size();i+=sizeof(Element)) {
            auto a=reinterpret_cast<const Element*>(e.data()+i);
            elements.push_back({a->semantic,a->index,DXGI_FORMAT(a->format),a->slot,a->offset,D3D11_INPUT_CLASSIFICATION(a->kind),a->step});
        }
        HR(dev->CreateInputLayout(elements.data(),UINT(elements.size()),v.data(),v.size(),&layout));
        vb=Buffer(dev,Read(root/"vb0.bin"),D3D11_BIND_VERTEX_BUFFER);ib=Buffer(dev,Read(root/"ib.bin"),D3D11_BIND_INDEX_BUFFER);
        for(UINT slot=0;slot<14;++slot)for(UINT stage=0;stage<2;++stage) {
            auto path=root/((stage?"ps-b":"vs-b")+std::to_string(slot)+".bin");
            if(fs::exists(path)) {
                auto& data=stage?pixelData[slot]:vertexData[slot];data=Read(path);
                (stage?pixelCB[slot]:vertexCB[slot])=Buffer(dev,data,D3D11_BIND_CONSTANT_BUFFER);
            }
        }
        Require((Word(pixelData[4],4)&(0x100000|0x80000))==0 && Word(pixelData[6],57*16)==0,"missing texture branch enabled");
        Require(!pixelCB[7] || pixelData[7]==Bytes(16),"unexpected PS eye control");
        Require(!(Word(vertexData[7],0)==0x41465736 && Word(vertexData[7],4)==1 &&
            Word(vertexData[7],12)==1 && Word(vertexData[7],8)<2),"unexpected VS eye override");
        Require(vertexData[2].size()>=96 && vertexData[12].size()>=384 && vertexData[13].size()>=48,"missing stereo projection arrays");
        // Unbound control is explicitly zero. Only used by the disabled AFW discard.
        pixelData[7]=Bytes(16);pixelCB[7]=Buffer(dev,pixelData[7],D3D11_BIND_CONSTANT_BUFFER);
        auto tex=meta.Values("-raw-t0_layout");auto pixels=Read(root/"raw-t0.bin");
        D3D11_TEXTURE2D_DESC td{};td.Width=UINT(tex[0]);td.Height=UINT(tex[1]);td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        Require(pixels.size()==size_t(td.Width)*td.Height*4,"texture size");
        D3D11_SUBRESOURCE_DATA init{pixels.data(),td.Width*4,0};ComPtr<ID3D11Texture2D> t;
        HR(dev->CreateTexture2D(&td,&init,&t));HR(dev->CreateShaderResourceView(t.Get(),nullptr,&source));
        auto sam=meta.Values("_s0");D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER(UINT(sam[0]));
        sd.AddressU=D3D11_TEXTURE_ADDRESS_MODE(UINT(sam[1]));sd.AddressV=D3D11_TEXTURE_ADDRESS_MODE(UINT(sam[2]));sd.AddressW=D3D11_TEXTURE_ADDRESS_MODE(UINT(sam[3]));
        sd.MipLODBias=float(sam[4]);sd.MaxAnisotropy=UINT(sam[5]);sd.ComparisonFunc=D3D11_COMPARISON_FUNC(UINT(sam[6]));
        sd.MinLOD=float(sam[7]);sd.MaxLOD=float(sam[8]);for(UINT j=0;j<4;++j)sd.BorderColor[j]=float(sam[9+j]);HR(dev->CreateSamplerState(&sd,&sampler));
        auto rs=meta.Values("_raster");D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_MODE(UINT(rs[0]));rd.CullMode=D3D11_CULL_MODE(UINT(rs[1]));
        rd.FrontCounterClockwise=BOOL(rs[2]);rd.DepthBias=INT(rs[3]);rd.DepthBiasClamp=float(rs[4]);rd.SlopeScaledDepthBias=float(rs[5]);
        rd.DepthClipEnable=BOOL(rs[6]);rd.ScissorEnable=BOOL(rs[7]);rd.MultisampleEnable=BOOL(rs[8]);rd.AntialiasedLineEnable=BOOL(rs[9]);
        Require(!rd.ScissorEnable,"unexpected scissor policy");HR(dev->CreateRasterizerState(&rd,&raster));
        auto ds=meta.Values("_depth_state");Require(ds[0]==1 && ds[1]==0 && ds[2]==4 && ds[3]==0,"unexpected Journal depth policy");
        D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        HR(dev->CreateDepthStencilState(&dd,&depth));
        auto bs=meta.Values("_blend"),rt=meta.Values("_blend_rt0");D3D11_BLEND_DESC bd{};bd.AlphaToCoverageEnable=BOOL(bs[0]);bd.IndependentBlendEnable=BOOL(bs[1]);
        Require(rt==std::vector<double>({1,5,6,1,1,6,1,15}),"unexpected UI transmittance blend");
        auto& b=bd.RenderTarget[0];b.BlendEnable=BOOL(rt[0]);b.SrcBlend=D3D11_BLEND(UINT(rt[1]));b.DestBlend=D3D11_BLEND(UINT(rt[2]));b.BlendOp=D3D11_BLEND_OP(UINT(rt[3]));
        b.SrcBlendAlpha=D3D11_BLEND(UINT(rt[4]));b.DestBlendAlpha=D3D11_BLEND(UINT(rt[5]));b.BlendOpAlpha=D3D11_BLEND_OP(UINT(rt[6]));b.RenderTargetWriteMask=UINT8(rt[7]);
        // Unused shader output 2 is directed to a scratch surface, never sampled.
        bd.RenderTarget[2].SrcBlend=bd.RenderTarget[2].SrcBlendAlpha=D3D11_BLEND_ONE;
        bd.RenderTarget[2].DestBlend=bd.RenderTarget[2].DestBlendAlpha=D3D11_BLEND_ZERO;
        bd.RenderTarget[2].BlendOp=bd.RenderTarget[2].BlendOpAlpha=D3D11_BLEND_OP_ADD;bd.RenderTarget[2].RenderTargetWriteMask=15;
        HR(dev->CreateBlendState(&bd,&blend));
    }
    void Render(const fs::path& output,int eye,int poisonKind) {
        ctx->ClearState();auto w=eye<0?width:width/2;
        Surface out(dev,w,height),scratch(dev,w,height);
        D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> dt;ComPtr<ID3D11DepthStencilView> dv;HR(dev->CreateTexture2D(&td,nullptr,&dt));HR(dev->CreateDepthStencilView(dt.Get(),nullptr,&dv));
        ctx->ClearDepthStencilView(dv.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
        // The captured blend uses ZERO for source alpha and INV_SRC_ALPHA
        // for destination alpha: this layer stores remaining transmittance.
        const float clear[4]={0,0,0,1};ctx->ClearRenderTargetView(out.rtv.Get(),clear);ctx->ClearRenderTargetView(scratch.rtv.Get(),clear);
        ID3D11RenderTargetView* rts[]={out.rtv.Get(),nullptr,scratch.rtv.Get()};ctx->OMSetRenderTargets(3,rts,dv.Get());ctx->OMSetDepthStencilState(depth.Get(),255);
        const auto bs=meta.Values("_blend");float factors[4];for(UINT j=0;j<4;++j)factors[j]=float(bs[3+j]);ctx->OMSetBlendState(blend.Get(),factors,UINT(bs[2]));
        ctx->RSSetState(raster.Get());D3D11_VIEWPORT vp{0,0,float(w),float(height),0,1};ctx->RSSetViewports(1,&vp);
        for(UINT slot=0;slot<14;++slot) {
            if(vertexCB[slot]) {
                auto data=vertexData[slot];
                if(eye>=0) {
                    // Select the eye's original object transform and projection;
                    // remove only side-by-side packing. No world depth warp.
                    if(slot==2 && eye==1)std::memcpy(data.data(),data.data()+48,48);
                    if(slot==12 && eye==1)std::memcpy(data.data()+256,data.data()+320,64);
                    if(slot==13)std::memset(data.data()+4,0,4);
                }
                ctx->UpdateSubresource(vertexCB[slot].Get(),0,nullptr,data.data(),0,0);
                ctx->VSSetConstantBuffers(slot,1,vertexCB[slot].GetAddressOf());
            }
            if(pixelCB[slot])ctx->PSSetConstantBuffers(slot,1,pixelCB[slot].GetAddressOf());
        }
        // Omitted textures are statically inactive for the audited CB values.
        // Two finite poison patterns additionally verify no output dependence.
        td.Width=td.Height=4;td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        std::array<float,64> values;for(size_t i=0;i<values.size();++i)values[i]=poisonKind?float(i%7+1)*17.f:0.03125f*float(i%5+1);
        D3D11_SUBRESOURCE_DATA initial{values.data(),64,0};ComPtr<ID3D11Texture2D> pt;
        poison.Reset();HR(dev->CreateTexture2D(&td,&initial,&pt));HR(dev->CreateShaderResourceView(pt.Get(),nullptr,&poison));
        for(UINT slot:{4u,76u,77u})ctx->PSSetShaderResources(slot,1,poison.GetAddressOf());
        ctx->PSSetSamplers(4,1,sampler.GetAddressOf());ctx->PSSetSamplers(0,1,sampler.GetAddressOf());ctx->PSSetShaderResources(0,1,source.GetAddressOf());
        ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
        ctx->IASetInputLayout(layout.Get());UINT stride=24,offset=0;ctx->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);
        ctx->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->DrawIndexedInstanced(6,eye<0?2:1,0,0,0);ctx->OMSetRenderTargets(0,nullptr,nullptr);
        Save(dev,ctx,out.texture.Get(),output);
    }
};
int main(int argc,char** argv) try {
    Require(argc==4,"usage: gpu-inputs output hardware|warp");const bool warp=std::string(argv[3])=="warp";
    Require(warp||std::string(argv[3])=="hardware","bad device");fs::path inputs=argv[1],output=argv[2];fs::create_directories(output);
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<ID3D11InfoQueue> queue;HR(dev.As(&queue));
    for(int sample=1;sample<=2;++sample) {
        const auto name="sample-"+std::to_string(sample);Replay replay(dev.Get(),ctx.Get(),inputs/name);
        for(int eye=-1;eye<2;++eye)for(int poison=0;poison<2;++poison) {
            replay.Render(output/(name+(eye<0?"-stereo":"-eye"+std::to_string(eye))+"-poison"+std::to_string(poison)+".bin"),eye,poison);
        }
        std::cout<<name<<": original stereo plus isolated left/right complete\n";
    }
    ctx->ClearState();UINT64 warnings=0;
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i) {
        SIZE_T size=0;HR(queue->GetMessage(i,nullptr,&size));Bytes bytes(size);auto* m=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(queue->GetMessage(i,m,&size));
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}
    }
    Require(!warnings,"D3D debug warnings");std::cout<<"PASS: 12 original-bytecode draws, no native scene input; scoring remains separate\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
