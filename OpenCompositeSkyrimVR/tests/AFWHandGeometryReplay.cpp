// Offline shape proof. Uses original vertex inputs or retained animated positions.
// No captured native target depth, color, masks, pixel shaders, or materials load.
// Optional color proof uses finished current-real and previous-real images.
#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <vector>
#include <stdexcept>
#include <cstring>
using Microsoft::WRL::ComPtr;
namespace fs=std::filesystem;
using Bytes=std::vector<unsigned char>;
void Check(bool b,const char* why){if(!b)throw std::runtime_error(why);}
void HR(HRESULT h){if(FAILED(h))throw std::runtime_error("D3D error "+std::to_string(uint32_t(h)));}
Bytes Read(const fs::path& p){std::ifstream f(p,std::ios::binary);Check(bool(f),p.string().c_str());return {std::istreambuf_iterator<char>(f),{}};}
struct Meta {
    std::map<std::string,std::vector<std::string>> fields;
    Meta(const fs::path& p){std::ifstream f(p);Check(bool(f),"metadata missing");std::string line;
        while(std::getline(f,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();auto at=line.find('=');
            if(at!=std::string::npos)fields[line.substr(0,at)].push_back(line.substr(at+1));}}
    std::string One(const std::string& k)const{const auto& v=fields.at(k);Check(v.size()==1,"ambiguous metadata");return v[0];}
    std::vector<double> Numbers(const std::string& k)const{auto s=One(k);for(auto& c:s)if(c==','||c==';')c=' ';
        std::istringstream in(s);std::vector<double> v;double n;while(in>>n)v.push_back(n);return v;}
};
ComPtr<ID3D11Buffer> Buffer(ID3D11Device* d,const Bytes& b,UINT bind){Check(!b.empty()&&b.size()<=16*1024*1024,"buffer size");
    D3D11_BUFFER_DESC desc{};desc.ByteWidth=UINT(b.size());desc.BindFlags=bind;D3D11_SUBRESOURCE_DATA data{b.data(),0,0};
    ComPtr<ID3D11Buffer> out;HR(d->CreateBuffer(&desc,&data,&out));return out;}
struct Element{char semantic[64];UINT index,format,slot,offset,classification,step;};
static_assert(sizeof(Element)==88);
struct Draw {
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11InputLayout> layout;ComPtr<ID3D11RasterizerState> raster;
    Bytes vertexCode,frameConstants;
    std::array<ComPtr<ID3D11Buffer>,14> cb;std::array<ComPtr<ID3D11Buffer>,32> vb;ComPtr<ID3D11Buffer> ib;
    std::array<ComPtr<ID3D11Buffer>,2> eyeControl;
    std::array<UINT,32> strides{},offsets{};UINT count,start,instances,first,indexOffset;INT base;DXGI_FORMAT indexFormat;
    D3D11_VIEWPORT viewport{};
    Draw(ID3D11Device* d,const fs::path& root,unsigned sample,unsigned index,const Meta& m,const fs::path& diagnostics,bool retainedOnly=false){
        const auto name="draw"+std::to_string(index),prefix="sample-"+std::to_string(sample)+"-"+name;
        auto read=[&](const std::string& s){return Read(root/(prefix+"-"+s+".bin"));};
        LoadDrawState(d,m,name);
        if(retainedOnly){
            // Reconstruction needs the original raster state and camera origins,
            // but no original mesh, layout, shader, bones, or material resources.
            frameConstants=read("vs-b12");
            Check(frameConstants.size()>=1344&&frameConstants.size()<=65536,"retained frame constants size");
            const auto range=m.Numbers(name+"-vs-b12_range");
            Check(range.size()==2&&range[0]==0&&(range[1]==4096||range[1]*16==frameConstants.size()),"unsupported retained ranged CB");
            return;
        }
        auto code=read("vs-bytecode");vertexCode=code;HR(d->CreateVertexShader(code.data(),code.size(),nullptr,&vs));
        ComPtr<ID3DBlob> text;HR(D3DDisassemble(code.data(),code.size(),0,nullptr,&text));
        if(sample==1){std::ofstream f(diagnostics/(name+"-vs.asm"));f.write(static_cast<char*>(text->GetBufferPointer()),text->GetBufferSize());}
        // Live V101 records have vertex CBs only. Refuse new unhandled resources.
        ComPtr<ID3D11ShaderReflection> reflection;HR(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection)));
        D3D11_SHADER_DESC sd{};HR(reflection->GetDesc(&sd));
        unsigned positions=0;
        for(UINT i=0;i<sd.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};HR(reflection->GetOutputParameterDesc(i,&p));
            if(std::string(p.SemanticName)=="POSITION"&&(p.SemanticIndex==1||p.SemanticIndex==2)){
                Check(p.Mask==15&&p.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32,"unsupported animated position output");positions|=1u<<(p.SemanticIndex-1);}}
        Check(positions==3,"current/previous animated positions missing");
        for(UINT i=0;i<sd.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};HR(reflection->GetResourceBindingDesc(i,&b));
            Check(b.Type==D3D_SIT_CBUFFER&&b.BindPoint<14&&b.BindCount==1,"unhandled vertex resource");
            Check(fs::exists(root/(prefix+"-vs-b"+std::to_string(b.BindPoint)+".bin")),"required CB missing");}
        for(UINT s=0;s<14;++s){auto p=root/(prefix+"-vs-b"+std::to_string(s)+".bin");if(!fs::exists(p))continue;
            auto bytes=Read(p);auto range=m.Numbers(name+"-vs-b"+std::to_string(s)+"_range");
            Check(range.size()==2&&range[0]==0&&(range[1]==4096||range[1]*16==bytes.size()),"unsupported ranged CB");
            if(s==7){Check(bytes.size()==16,"eye control layout");UINT v[4]{};memcpy(v,bytes.data(),16);
                Check(!(v[0]==0x41465736&&v[1]==1&&v[3]==1),"capture contains active eye override");}
            if(s==12)frameConstants=bytes;
            cb[s]=Buffer(d,bytes,D3D11_BIND_CONSTANT_BUFFER);}
        D3D11_SHADER_INPUT_BIND_DESC control{};HR(reflection->GetResourceBindingDescByName("AFWEngineEyeV1",&control));
        D3D11_SHADER_BUFFER_DESC controlDesc{};HR(reflection->GetConstantBufferByName("AFWEngineEyeV1")->GetDesc(&controlDesc));
        Check(control.BindPoint==7&&control.BindCount==1&&controlDesc.Size==16,"unaudited physical-eye control");
        for(UINT eye=0;eye<2;++eye){UINT values[]{0x41465736,1,eye,1};Bytes bytes(sizeof(values));memcpy(bytes.data(),values,sizeof(values));eyeControl[eye]=Buffer(d,bytes,D3D11_BIND_CONSTANT_BUFFER);}
        auto elements=read("layout-elements");Check(elements.size()%sizeof(Element)==0,"layout size");std::vector<D3D11_INPUT_ELEMENT_DESC> desc;
        std::set<UINT> slots;
        for(size_t j=0;j<elements.size();j+=sizeof(Element)){const auto* e=reinterpret_cast<const Element*>(elements.data()+j);
            Check(e->slot<32&&memchr(e->semantic,0,64),"bad layout entry");
            desc.push_back({e->semantic,e->index,DXGI_FORMAT(e->format),e->slot,e->offset,D3D11_INPUT_CLASSIFICATION(e->classification),e->step});slots.insert(e->slot);}
        HR(d->CreateInputLayout(desc.data(),UINT(desc.size()),code.data(),code.size(),&layout));
        for(auto slot:slots){auto binding=m.Numbers(name+"-vb"+std::to_string(slot)+"_binding");Check(binding.size()==2,"VB binding");
            strides[slot]=UINT(binding[0]);offsets[slot]=UINT(binding[1]);vb[slot]=Buffer(d,read("vb"+std::to_string(slot)),D3D11_BIND_VERTEX_BUFFER);}
        auto idx=m.Numbers(name+"_index_binding");Check(idx.size()==2,"IB binding");indexFormat=DXGI_FORMAT(UINT(idx[0]));indexOffset=UINT(idx[1]);
        Check(indexFormat==DXGI_FORMAT_R16_UINT||indexFormat==DXGI_FORMAT_R32_UINT,"index format");ib=Buffer(d,read("ib"),D3D11_BIND_INDEX_BUFFER);
    }
    void LoadDrawState(ID3D11Device* d,const Meta& m,const std::string& name){
        Check(m.One(name+"_kind")=="2","expected original stereo instanced draw");auto a=m.Numbers(name+"_args");Check(a.size()==5,"draw args");
        count=UINT(a[0]);instances=UINT(a[1]);start=UINT(a[2]);base=INT(a[3]);first=UINT(a[4]);Check(instances==2&&first==0,"expected eye instances 0 and 1");
        auto r=m.Numbers(name+"_raster");Check(r.size()==10&&!r[7]&&m.One(name+"_scissors")=="0","unsupported scissor");
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_MODE(UINT(r[0]));rd.CullMode=D3D11_CULL_MODE(UINT(r[1]));rd.FrontCounterClockwise=BOOL(r[2]);
        rd.DepthBias=INT(r[3]);rd.DepthBiasClamp=float(r[4]);rd.SlopeScaledDepthBias=float(r[5]);rd.DepthClipEnable=BOOL(r[6]);
        rd.ScissorEnable=BOOL(r[7]);rd.MultisampleEnable=BOOL(r[8]);rd.AntialiasedLineEnable=BOOL(r[9]);HR(d->CreateRasterizerState(&rd,&raster));
        auto vp=m.Numbers(name+"_viewports");Check(vp.size()==7&&vp[0]==1,"one viewport required");
        viewport={float(vp[1]),float(vp[2]),float(vp[3]),float(vp[4]),float(vp[5]),float(vp[6])};
    }
    void Bind(ID3D11DeviceContext* c,int eye,UINT eyeWidth){
        ID3D11Buffer* buffers[32]{};for(UINT i=0;i<32;++i)buffers[i]=vb[i].Get();c->IASetVertexBuffers(0,32,buffers,strides.data(),offsets.data());
        for(UINT i=0;i<14;++i)buffers[i]=cb[i].Get();c->VSSetConstantBuffers(0,14,buffers);
        if(eye>=0)c->VSSetConstantBuffers(7,1,eyeControl[eye].GetAddressOf());
        c->VSSetShader(vs.Get(),nullptr,0);c->IASetInputLayout(layout.Get());c->IASetIndexBuffer(ib.Get(),indexFormat,indexOffset);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->RSSetState(raster.Get());
        auto vp=viewport;if(eye>=0)vp.TopLeftX-=eye*eyeWidth;c->RSSetViewports(1,&vp);
    }
    void Issue(ID3D11DeviceContext* c,int eye,UINT eyeWidth){
        Bind(c,eye,eyeWidth);
        // StartInstanceLocation offsets per-instance vertex data, not the
        // shader's SV_InstanceID. Select the physical eye explicitly via b7.
        c->DrawIndexedInstanced(count,eye<0?2:1,start,base,0);
    }
};
void Save(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* tex,const fs::path& path){
    D3D11_TEXTURE2D_DESC desc{};tex->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> read;HR(d->CreateTexture2D(&desc,nullptr,&read));c->CopyResource(read.Get(),tex);D3D11_MAPPED_SUBRESOURCE mapped{};
    HR(c->Map(read.Get(),0,D3D11_MAP_READ,0,&mapped));std::ofstream f(path,std::ios::binary);const char magic[8]="AFWTEX1";
    Check(desc.Format==DXGI_FORMAT_D32_FLOAT||desc.Format==DXGI_FORMAT_R32_FLOAT||desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM,"unsupported output format");
    const UINT header[]{1,36,desc.Width,desc.Height,desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM?28u:41u,4,desc.Width*4};f.write(magic,8);f.write(reinterpret_cast<const char*>(header),sizeof(header));
    for(UINT y=0;y<desc.Height;++y)f.write(static_cast<const char*>(mapped.pData)+size_t(y)*mapped.RowPitch,desc.Width*4);
    c->Unmap(read.Get(),0);Check(bool(f),"depth write failed");
}
#include "AFWHandGeometryColorReplay.h"
#include "AFWHandGeometryStreamReplay.h"
#ifndef AFW_HAND_GEOMETRY_HELPERS_ONLY
int main(int argc,char** argv)try{
    const bool completedPrefix=argc>1&&std::string(argv[argc-1])=="--completed-prefix";
    if(completedPrefix)--argc;
    Check(argc==4||(argc>=6&&argc<=8),"usage: geometry-directory new-output hardware|warp [color-inputs shader [current-only|stream|stream-unbatched|captured-stream [repair]]]");fs::path root=argv[1],out=argv[2];
    Check(std::string(argv[3])=="hardware"||std::string(argv[3])=="warp","unknown renderer");
    const bool repair=argc==8;Check(!repair||std::string(argv[7])=="repair","unknown composition mode");
    const bool colored=argc>=6,capturedStream=argc>=7&&std::string(argv[6])=="captured-stream";
    const bool unbatched=argc>=7&&std::string(argv[6])=="stream-unbatched";
    const bool streamed=capturedStream||unbatched||(argc>=7&&std::string(argv[6])=="stream"),currentOnly=argc>=7&&!streamed;
    Check(!currentOnly||std::string(argv[6])=="current-only","unknown color mode");
    Check(!fs::exists(out),"output already exists");
    const unsigned samples=completedPrefix?4:8;
    if(!completedPrefix){Check(!fs::exists(root/"failure.txt"),"capture failed");Meta complete(root/"complete.txt");Check(complete.One("frames")=="8","incomplete geometry capture");}
    // Explicit offline salvage only. The auditor independently joins each
    // sample to a committed source pair; no failed sample is rendered here.
    for(unsigned sample=1;sample<=samples;++sample){Meta m(root/("sample-"+std::to_string(sample)+".txt"));
        Check(m.One("bundle_complete")=="1"&&m.One("source_pair_committed")=="1","uncommitted prefix sample");
        Check(m.One("original_draws_only")=="1"&&m.One("render_policy_changed")=="0","unexpected capture policy");}
    fs::create_directories(out/"shaders");ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[3])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    ComPtr<ID3D11InfoQueue> messages;HR(d.As(&messages));
    unsigned draws=0,projectionDraws=0;
    for(unsigned sample=1;sample<=samples;++sample){if(colored&&sample%4)continue;
        Meta m(root/("sample-"+std::to_string(sample)+".txt"));Check(m.One("bundle_complete")=="1"&&m.One("source_pair_committed")=="1","uncommitted sample");
        const UINT w=UINT(std::stoul(m.One("width"))),h=UINT(std::stoul(m.One("height")));Check(w>0&&w*2<=16384&&h>0&&h<=16384,"surface dimensions");
        std::vector<Draw> batch;for(unsigned i=1;i<=std::stoul(m.One("draws"));++i)batch.emplace_back(d.Get(),root,sample,i,m,out/"shaders",capturedStream);
        const auto dir=out/("sample-"+std::to_string(sample));fs::create_directory(dir);
        std::unique_ptr<HandGeometryStreamReplay> stream;
        if(streamed)stream=std::make_unique<HandGeometryStreamReplay>(d.Get(),fs::path(argv[5]).parent_path()/"player-geometry-stream.hlsl",!unbatched);
        for(int eye=colored?0:-1;eye<2;++eye){c->ClearState();D3D11_TEXTURE2D_DESC desc{};desc.Width=eye<0?w*2:w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
            desc.Format=DXGI_FORMAT_D32_FLOAT;desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;ComPtr<ID3D11Texture2D> tex;HR(d->CreateTexture2D(&desc,nullptr,&tex));
            ComPtr<ID3D11DepthStencilView> dv;HR(d->CreateDepthStencilView(tex.Get(),nullptr,&dv));c->ClearDepthStencilView(dv.Get(),D3D11_CLEAR_DEPTH,1,0);c->OMSetRenderTargets(0,nullptr,dv.Get());
            D3D11_DEPTH_STENCIL_DESC dz{};dz.DepthEnable=TRUE;dz.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dz.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
            ComPtr<ID3D11DepthStencilState> ds;HR(d->CreateDepthStencilState(&dz,&ds));c->OMSetDepthStencilState(ds.Get(),0);
            ComPtr<ID3D11Texture2D> color;ComPtr<ID3D11RenderTargetView> rtv;
            std::unique_ptr<HandGeometryColorReplay> proof;
            if(colored){auto cd=desc;cd.Format=DXGI_FORMAT_R8G8B8A8_UNORM;cd.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
                HR(d->CreateTexture2D(&cd,nullptr,&color));HR(d->CreateRenderTargetView(color.Get(),nullptr,&rtv));const float clear[4]{};
                c->ClearRenderTargetView(rtv.Get(),clear);c->OMSetRenderTargets(1,rtv.GetAddressOf(),dv.Get());
                proof=std::make_unique<HandGeometryColorReplay>(d.Get(),fs::path(argv[4])/("sample-"+std::to_string(sample)+"-eye-"+std::to_string(eye)),argv[5],w,h,sample,eye,m,currentOnly,repair);
                proof->Bind(c.Get());}
            if(streamed){
                // Simulate retaining animated geometry on the original REAL
                // source draw, then erase the original shader/mesh bindings.
                if(capturedStream)stream->LoadCaptured(d.Get(),root,sample,m,batch,1-eye);
                else for(auto& draw:batch)stream->Capture(d.Get(),c.Get(),draw,1-eye,w);
                c->ClearState();c->OMSetRenderTargets(1,rtv.GetAddressOf(),dv.Get());c->OMSetDepthStencilState(ds.Get(),0);proof->Bind(c.Get());
                stream->Replay(c.Get(),batch,eye,w);draws+=UINT(batch.size());projectionDraws+=stream->lastProjectionDraws;
            } else for(auto& draw:batch){draw.Issue(c.Get(),eye,w);++draws;++projectionDraws;}
            Save(d.Get(),c.Get(),tex.Get(),dir/(eye<0?"stereo-depth.afw":"eye-"+std::to_string(eye)+"-depth.afw"));
            if(colored)Save(d.Get(),c.Get(),color.Get(),dir/("eye-"+std::to_string(eye)+"-color.afw"));
            if(colored)proof->Composite(d.Get(),c.Get(),color.Get(),tex.Get(),dir,eye);
        }
        std::cout<<"sample "<<sample<<" complete originalDraws="<<batch.size()<<"\n";
    }
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T n=0;HR(messages->GetMessage(i,nullptr,&n));Bytes b(n);auto* msg=reinterpret_cast<D3D11_MESSAGE*>(b.data());HR(messages->GetMessage(i,msg,&n));Check(msg->Severity>D3D11_MESSAGE_SEVERITY_WARNING,msg->pDescription);}
    std::ofstream result(out/"result.json");result<<"{\"draws\":"<<draws<<",\"frames\":"<<(colored?samples/4:samples)<<",\"completedPrefixOnly\":"<<(completedPrefix?"true":"false")<<",\"finishedRealColorReconstruction\":"<<(colored?"true":"false")<<",\"historyEnabled\":"<<(colored&&!currentOnly?"true":"false")
        <<",\"retainedVertices\":"<<(streamed?"true":"false")<<",\"readsRecordedStream\":"<<(capturedStream?"true":"false")
        <<",\"originalDeformationDrawsDuringReplay\":"<<(capturedStream?0:draws)
        <<",\"originalVertexResourcesLoaded\":"<<(capturedStream?"false":"true")
        <<",\"projectionDraws\":"<<projectionDraws
        <<",\"gapRepairEnabled\":"<<(repair?"true":"false")
        <<",\"nativeTargetGPUInputs\":0,\"pixelMaterialReplay\":false,\"qualityValidated\":false,\"performanceRepresentative\":false}\n";
    std::cout<<"PASS animated geometry replay; color="<<colored<<" draws="<<draws<<"; no D3D warnings\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
#endif
