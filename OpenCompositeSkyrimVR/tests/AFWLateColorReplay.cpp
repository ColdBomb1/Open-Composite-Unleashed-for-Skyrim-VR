// Offline replay of real V87/V88 pairs. No Skyrim hooks or installed shaders.
#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <vector>
#include <array>
#include <cstring>
#include <stdexcept>
using Microsoft::WRL::ComPtr;
static unsigned checks=0;
static void Check(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
static void HR(HRESULT hr){if(FAILED(hr))throw std::runtime_error("HRESULT "+std::to_string(unsigned(hr)));}
#include "AFWBandwidthBenchmark.h"
using Bytes=std::vector<uint8_t>;
static Bytes Read(const std::filesystem::path& path){
    std::ifstream f(path,std::ios::binary);Check(bool(f),"missing capture file");return {std::istreambuf_iterator<char>(f),{}};
}
template<class T>static T Value(const Bytes& data){Check(data.size()==sizeof(T),"structure size mismatch");T v;memcpy(&v,data.data(),sizeof(v));return v;}
struct Bundle {
    std::filesystem::path root;std::string prefix;std::map<std::string,std::string> metadata;
    Bundle(const std::filesystem::path& path,unsigned eye):root(path),prefix("eye-"+std::to_string(eye)+"-"){
        std::ifstream f(root/("eye-"+std::to_string(eye)+".txt"));Check(bool(f),"missing metadata");
        std::string line;while(std::getline(f,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();auto at=line.find('=');
            Check(at!=std::string::npos&&metadata.emplace(line.substr(0,at),line.substr(at+1)).second,"invalid metadata");}
        Check(metadata.at("bundle_complete")=="1"&&metadata.at("original_draws_unchanged")=="1","incomplete bundle");
    }
    Bytes Blob(const std::string& name)const{return Read(root/(prefix+name+".bin"));}
    template<class T>T Struct(const std::string& name)const{return Value<T>(Blob(name));}
    UINT Number(const std::string& name)const{return UINT(std::stoul(metadata.at(name)));}
    std::vector<UINT> Numbers(const std::string& name)const{
        auto value=metadata.at(name);for(auto& v:value)if(v==',')v=' ';std::istringstream in(value);
        std::vector<UINT> out;UINT n;while(in>>n)out.push_back(n);return out;
    }
};
struct Texture {
    ComPtr<ID3D11Texture2D> texture;D3D11_TEXTURE2D_DESC desc{};Bytes initial;
    Texture(ID3D11Device* d,const Bundle& b,const std::string& name){
        desc=b.Struct<D3D11_TEXTURE2D_DESC>(name+"-desc");initial=b.Blob(name);
        Check(desc.MipLevels==1&&desc.ArraySize==1&&desc.SampleDesc.Count==1,"unsupported texture");
        const auto layout=b.Numbers(name+"_layout");Check(layout.size()==4&&layout[0]==desc.Width&&layout[1]==desc.Height&&layout[2]==desc.Format,"texture layout mismatch");
        Check(initial.size()==size_t(desc.Width)*desc.Height*layout[3],"texture bytes mismatch");
        desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=desc.MiscFlags=0;
        D3D11_SUBRESOURCE_DATA init{initial.data(),desc.Width*layout[3],0};HR(d->CreateTexture2D(&desc,&init,&texture));
    }
    void Restore(ID3D11DeviceContext* c){c->UpdateSubresource(texture.Get(),0,nullptr,initial.data(),UINT(initial.size()/desc.Height),0);}
    ComPtr<ID3D11ShaderResourceView> SRV(ID3D11Device* d,const D3D11_SHADER_RESOURCE_VIEW_DESC* vd=nullptr){
        ComPtr<ID3D11ShaderResourceView> srv;HR(d->CreateShaderResourceView(texture.Get(),vd,&srv));return srv;
    }
    Bytes Readback(ID3D11Device* d,ID3D11DeviceContext* c){
        auto stagingDesc=desc;stagingDesc.BindFlags=0;stagingDesc.Usage=D3D11_USAGE_STAGING;stagingDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;HR(d->CreateTexture2D(&stagingDesc,nullptr,&staging));c->CopyResource(staging.Get(),texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));Bytes result(initial.size());const auto pitch=result.size()/desc.Height;
        for(UINT y=0;y<desc.Height;++y)memcpy(result.data()+y*pitch,static_cast<uint8_t*>(mapped.pData)+y*mapped.RowPitch,pitch);
        c->Unmap(staging.Get(),0);return result;
    }
};
static ComPtr<ID3D11Buffer> Buffer(ID3D11Device* d,const Bundle& b,const std::string& name,UINT flags){
    auto desc=b.Struct<D3D11_BUFFER_DESC>(name+"-desc");auto bytes=b.Blob(name);
    Check(desc.ByteWidth==bytes.size()&&desc.BindFlags==flags,"buffer layout mismatch");
    desc.Usage=D3D11_USAGE_IMMUTABLE;desc.CPUAccessFlags=0;D3D11_SUBRESOURCE_DATA init{bytes.data(),0,0};
    ComPtr<ID3D11Buffer> result;HR(d->CreateBuffer(&desc,&init,&result));return result;
}
struct Stage {
    std::string name;Texture output,depth;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> original,selective;
    ComPtr<ID3D11InputLayout> layout;ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depthState;ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11Buffer> vb,ib;std::map<UINT,ComPtr<ID3D11Buffer>> constants;
    std::vector<ComPtr<ID3D11ShaderResourceView>> inputs;std::vector<ComPtr<ID3D11SamplerState>> samplers;
    D3D11_VIEWPORT viewport{};D3D11_RECT scissor{};std::array<float,4> factors{};
    UINT stride=0,vertexOffset=0,indexOffset=0,stencil=0,sampleMask=0,scissorCount=0;
    DXGI_FORMAT indexFormat{};
    Stage(ID3D11Device* d,const Bundle& b,const std::string& stage,const std::filesystem::path& shaders):
        name(stage),output(d,b,stage+"-output"),depth(d,b,stage+"-depth"){
        auto r=b.Struct<D3D11_RENDER_TARGET_VIEW_DESC>(name+"-rtv");HR(d->CreateRenderTargetView(output.texture.Get(),&r,&rtv));
        auto ds=b.Struct<D3D11_DEPTH_STENCIL_VIEW_DESC>(name+"-dsv");HR(d->CreateDepthStencilView(depth.texture.Get(),&ds,&dsv));
        auto v=b.Blob(name+"-vs"),p=b.Blob(name+"-ps");
        Check(v==Read(shaders/"original.vso")&&p==Read(shaders/(name=="tone"?"tonemap.pso":"fullscreen.pso")),"unqualified original bytecode");
        HR(d->CreateVertexShader(v.data(),v.size(),nullptr,&vs));HR(d->CreatePixelShader(p.data(),p.size(),nullptr,&original));
        const auto wrapped=Read(shaders/(name=="tone"?"tonemap-clip.pso":"fullscreen-clip.pso"));
        HR(d->CreatePixelShader(wrapped.data(),wrapped.size(),nullptr,&selective));
        // The engine quad packs UV as half2 at byte 16 (stride 20); bytes 12..15
        // are unused by this exact VS. Original-output replay validates this.
        const D3D11_INPUT_ELEMENT_DESC elements[]{
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R16G16_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
        HR(d->CreateInputLayout(elements,2,v.data(),v.size(),&layout));
        auto rd=b.Struct<D3D11_RASTERIZER_DESC>(name+"-raster");HR(d->CreateRasterizerState(&rd,&raster));
        auto dd=b.Struct<D3D11_DEPTH_STENCIL_DESC>(name+"-depth-state");
        Check(!dd.DepthEnable&&dd.StencilEnable&&dd.FrontFace.StencilFunc==D3D11_COMPARISON_NOT_EQUAL&&dd.BackFace.StencilFunc==D3D11_COMPARISON_NOT_EQUAL,
            "unknown depth/stencil predicate");
        for(const auto face:{dd.FrontFace,dd.BackFace})Check(face.StencilFailOp==D3D11_STENCIL_OP_KEEP&&face.StencilDepthFailOp==D3D11_STENCIL_OP_KEEP&&face.StencilPassOp==D3D11_STENCIL_OP_KEEP,"capture has mutable stencil");
        HR(d->CreateDepthStencilState(&dd,&depthState));auto bd=b.Struct<D3D11_BLEND_DESC>(name+"-blend");
        Check(!bd.RenderTarget[0].BlendEnable&&!bd.AlphaToCoverageEnable&&bd.RenderTarget[0].RenderTargetWriteMask==15,"capture blends with uncaptured prior output");
        HR(d->CreateBlendState(&bd,&blend));factors=b.Struct<std::array<float,4>>(name+"-blend-factors");
        viewport=b.Struct<D3D11_VIEWPORT>(name+"-viewport");scissor=b.Struct<D3D11_RECT>(name+"-scissor");
        scissorCount=b.Number(name+"_scissor_count");stencil=b.Number(name+"_stencil_ref");sampleMask=b.Number(name+"_sample_mask");
        Check(stencil==255&&scissorCount<=1,"unsupported draw state");
        vb=Buffer(d,b,name+"-vb",D3D11_BIND_VERTEX_BUFFER);ib=Buffer(d,b,name+"-ib",D3D11_BIND_INDEX_BUFFER);
        const auto vertex=b.Numbers(name+"_vb_binding"),index=b.Numbers(name+"_ib_binding");
        Check(vertex.size()==2&&index.size()==2,"invalid geometry binding");stride=vertex[0];vertexOffset=vertex[1];indexFormat=DXGI_FORMAT(index[0]);indexOffset=index[1];
        Check(stride==20&&vertexOffset==0&&indexOffset==0&&indexFormat==DXGI_FORMAT_R16_UINT,"unsupported quad layout");
        for(UINT slot:name=="tone"?std::vector<UINT>{2,6,12}:std::vector<UINT>{2}){
            auto cbName=name+"-ps-b"+std::to_string(slot);const auto range=b.Numbers(cbName+"_range");
            Check(range==std::vector<UINT>{0,4096},"ranged constants need explicit replay support");constants.emplace(slot,Buffer(d,b,cbName,D3D11_BIND_CONSTANT_BUFFER));}
        for(unsigned i=0;i<(name=="tone"?3u:1u);++i){auto sd=b.Struct<D3D11_SAMPLER_DESC>(name+"-sampler"+std::to_string(i));
            ComPtr<ID3D11SamplerState> sampler;HR(d->CreateSamplerState(&sd,&sampler));samplers.push_back(sampler);}
    }
    void Draw(ID3D11DeviceContext* c,bool candidate){
        c->IASetInputLayout(layout.Get());auto vertex=vb.Get();c->IASetVertexBuffers(0,1,&vertex,&stride,&vertexOffset);
        c->IASetIndexBuffer(ib.Get(),indexFormat,indexOffset);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(candidate?selective.Get():original.Get(),nullptr,0);
        c->RSSetState(raster.Get());c->RSSetViewports(1,&viewport);c->RSSetScissorRects(scissorCount,&scissor);
        c->OMSetDepthStencilState(depthState.Get(),stencil);c->OMSetBlendState(blend.Get(),factors.data(),sampleMask);
        auto target=rtv.Get();c->OMSetRenderTargets(1,&target,dsv.Get());
        for(auto& [slot,buffer]:constants){auto p=buffer.Get();c->PSSetConstantBuffers(slot,1,&p);}
        for(UINT i=0;i<inputs.size();++i){auto p=inputs[i].Get();c->PSSetShaderResources(i,1,&p);auto s=samplers[i].Get();c->PSSetSamplers(i,1,&s);}
        c->DrawIndexed(6,0,0);
        ID3D11ShaderResourceView* nil[3]{};c->PSSetShaderResources(0,3,nil);c->OMSetRenderTargets(0,nullptr,nullptr);
    }
};
static uint32_t Pixel(const Bytes& bytes,size_t i){uint32_t p;memcpy(&p,bytes.data()+4*i,4);return p;}
static uint64_t Differences(const Bytes& a,const Bytes& b){Check(a.size()==b.size(),"readback size");uint64_t n=0;for(size_t i=0;i<a.size()/4;++i)n+=Pixel(a,i)!=Pixel(b,i);return n;}
static unsigned MaximumError(const Bytes& a,const Bytes& b){Check(a.size()==b.size(),"byte comparison size");unsigned error=0;for(size_t i=0;i<a.size();++i)error=std::max(error,unsigned(std::abs(int(a[i])-int(b[i]))));return error;}
int main(int argc,char** argv)try{
    Check(argc==4||argc==5,"usage: capture-dir V86-shader-dir hardware|warp [benchmark|benchmark-preserve]");
    const bool preserve=argc==5&&std::string(argv[4])=="benchmark-preserve";
    const std::filesystem::path captures=argv[1],shaders=argv[2];const bool benchmark=preserve||(argc==5&&std::string(argv[4])=="benchmark");
    Check(argc==4||benchmark,"unknown option");Check(std::string(argv[3])=="hardware"||std::string(argv[3])=="warp","unknown device");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;HR(D3D11CreateDevice(nullptr,std::string(argv[3])=="hardware"?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,
        benchmark?0:D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;if(!benchmark)HR(d.As(&messages));
    ComPtr<IDXGIDevice> dxgi;HR(d.As(&dxgi));ComPtr<IDXGIAdapter> adapter;HR(dxgi->GetAdapter(&adapter));DXGI_ADAPTER_DESC adapterDesc{};HR(adapter->GetDesc(&adapterDesc));
    std::wcout<<L"adapter="<<adapterDesc.Description<<'\n';
    for(unsigned eye=0;eye<2;++eye){
        c->ClearState();Bundle bundle(captures,eye);Stage tone(d.Get(),bundle,"tone",shaders),vr(d.Get(),bundle,"vr",shaders);
        const auto w=tone.output.desc.Width,h=tone.output.desc.Height;Check(w==vr.output.desc.Width&&h==vr.output.desc.Height&&w%2==0,"output domain mismatch");
        Texture coverage(d.Get(),bundle,"coverage");auto coverageView=coverage.SRV(d.Get());c->PSSetShaderResources(126,1,coverageView.GetAddressOf());
        std::array<Texture,3> inputs{Texture(d.Get(),bundle,"tone-t0"),Texture(d.Get(),bundle,"tone-t1"),Texture(d.Get(),bundle,"tone-t2")};
        for(unsigned i=0;i<3;++i){auto desc=bundle.Struct<D3D11_SHADER_RESOURCE_VIEW_DESC>("tone-srv"+std::to_string(i));tone.inputs.push_back(inputs[i].SRV(d.Get(),&desc));}
        auto desc=bundle.Struct<D3D11_SHADER_RESOURCE_VIEW_DESC>("vr-srv0");vr.inputs.push_back(tone.output.SRV(d.Get(),&desc));
        std::array<UINT,4> params{w,h,eye,1};D3D11_BUFFER_DESC cbDesc{};cbDesc.ByteWidth=sizeof(params);cbDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init{params.data(),0,0};ComPtr<ID3D11Buffer> control;HR(d->CreateBuffer(&cbDesc,&init,&control));c->PSSetConstantBuffers(13,1,control.GetAddressOf());
        // Cost floor for an independent late repair: protect all large shader
        // inputs and both original stencils before subsequent passes can reuse
        // them. Live integration would also need constants, geometry, UI and
        // output ownership. Those extra costs are NOT included by this option.
        std::vector<std::pair<ComPtr<ID3D11Texture2D>,ID3D11Texture2D*>> backups;
        if(preserve)for(auto* texture:{&inputs[0],&inputs[1],&inputs[2],&tone.depth,&vr.depth}){
            ComPtr<ID3D11Texture2D> backup;HR(d->CreateTexture2D(&texture->desc,nullptr,&backup));
            backups.emplace_back(backup,texture->texture.Get());}
        auto draw=[&](bool candidate){
            if(candidate)for(auto& [copy,source]:backups)c->CopyResource(copy.Get(),source);
            tone.Draw(c.Get(),candidate);vr.Draw(c.Get(),candidate);
        };
        // Seed only to preserve pixels rejected by the captured hidden stencil.
        // The poison test below independently proves visible pixels are drawn.
        tone.output.Restore(c.Get());vr.output.Restore(c.Get());draw(false);
        auto originalTone=tone.output.Readback(d.Get(),c.Get()),originalVR=vr.output.Readback(d.Get(),c.Get());
        const auto toneDiff=Differences(originalTone,tone.output.initial),vrDiff=Differences(originalVR,vr.output.initial);
        const auto toneError=MaximumError(originalTone,tone.output.initial),vrError=MaximumError(originalVR,vr.output.initial);
        std::cout<<"ORIGINAL eye="<<eye<<" toneMismatch="<<toneDiff<<" vrMismatch="<<vrDiff<<" toneMaxChannelError="<<toneError<<" vrMaxChannelError="<<vrError<<'\n';
        // Capture came from RTX hardware. Software math can round an 8-bit
        // channel differently; retained candidate comparison stays exact on
        // each adapter and never uses this cross-adapter tolerance.
        const unsigned captureTolerance=std::string(argv[3])=="warp"?1:0;
        Check(toneError<=captureTolerance&&vrError<=2*captureTolerance,"original bytecode replay did not reproduce real captured outputs");
        // Isolate the second pass from the first pass's quantization: with the
        // captured tone output as input, VR must stay within one channel unit.
        tone.output.Restore(c.Get());vr.Draw(c.Get(),false);
        const auto isolatedVRError=MaximumError(vr.output.Readback(d.Get(),c.Get()),vr.output.initial);
        Check(isolatedVRError<=captureTolerance,"isolated VR original replay mismatch");
        std::cout<<"ISOLATED_VR eye="<<eye<<" maxChannelError="<<isolatedVRError<<'\n';
        const float poison[]{.831f,.247f,.619f,.153f};
        auto reset=[&]{c->ClearRenderTargetView(tone.rtv.Get(),poison);c->ClearRenderTargetView(vr.rtv.Get(),poison);};
        reset();const auto cleared=tone.output.Readback(d.Get(),c.Get());draw(false);
        originalTone=tone.output.Readback(d.Get(),c.Get());originalVR=vr.output.Readback(d.Get(),c.Get());
        uint64_t visible=0;for(size_t i=0;i<size_t(w)*h;++i){if(tone.depth.initial[i*4+3]!=255){++visible;for(size_t channel=0;channel<4;++channel)Check(unsigned(std::abs(int(originalTone[i*4+channel])-int(tone.output.initial[i*4+channel])))<=captureTolerance,"tone replay did not overwrite poison");}}
        Check(visible>100000&&Differences(originalTone,cleared)>100000,"vacuous original replay");
        reset();draw(true);auto selectiveTone=tone.output.Readback(d.Get(),c.Get()),selectiveVR=vr.output.Readback(d.Get(),c.Get());
        uint64_t retained=0,omitted=0,changed=0;
        for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){size_t i=size_t(y)*w+x;bool keep=x/(w/2)==eye||coverage.initial[i]==255;
            if(keep){++retained;Check(Pixel(selectiveTone,i)==Pixel(originalTone,i),"retained tone pixel mismatch");Check(Pixel(selectiveVR,i)==Pixel(originalVR,i),"retained VR pixel mismatch");}
            else{++omitted;changed+=Pixel(selectiveVR,i)!=Pixel(originalVR,i);}}
        Check(changed>100000,"selective omission was not exercised");
        // A late native fallback cannot submit this sparse target: changed
        // omitted pixels are the positive failure control. With the ORIGINAL
        // inputs still retained, replaying both original draws repairs it.
        // This fixture does not prove those inputs survive until live Submit.
        draw(false);
        Check(tone.output.Readback(d.Get(),c.Get())==originalTone&&vr.output.Readback(d.Get(),c.Get())==originalVR,"original replay failed to repair sparse fallback output");
        params[3]=0;c->UpdateSubresource(control.Get(),0,nullptr,params.data(),0,0);reset();draw(true);
        Check(tone.output.Readback(d.Get(),c.Get())==originalTone&&vr.output.Readback(d.Get(),c.Get())==originalVR,"disabled candidate not full original output");
        Check(tone.depth.Readback(d.Get(),c.Get())==tone.depth.initial&&vr.depth.Readback(d.Get(),c.Get())==vr.depth.initial,"original depth/stencil modified");
        params[3]=1;c->UpdateSubresource(control.Get(),0,nullptr,params.data(),0,0);
        std::cout<<"PASS eye="<<eye<<" sequence="<<bundle.Number("sequence")<<" retainedPixels="<<retained<<" omittedCandidates="<<omitted<<" changedOmittedPixels="<<changed<<" visibleOriginalPixels="<<visible<<" originalReplayExact="<<(!toneDiff&&!vrDiff)<<" candidateRetainedExact=1 disabledExact=1 depthStencilExact=1 repairWithRetainedInputsExact=1\n";
        if(benchmark){std::string label=std::string(preserve?"real_late_color_preserve_eye":"real_late_color_eye")+std::to_string(eye);BandwidthBenchmark(d.Get(),c.Get(),label.c_str(),draw,true);}
    }
    c->ClearState();c->Flush();
    if(messages)for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;HR(messages->GetMessage(i,nullptr,&size));Bytes bytes(size);auto message=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());HR(messages->GetMessage(i,message,&size));Check(message->Severity>D3D11_MESSAGE_SEVERITY_WARNING,message->pDescription);}
    std::cout<<"PASS real late-color replay checks="<<checks<<" offlineOnly=1 wholeFrameSafetyProven=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
