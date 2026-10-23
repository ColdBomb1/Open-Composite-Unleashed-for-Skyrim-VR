#include "AFWCompactFeatureFixture.h"
#include <nlohmann/json.hpp>
using JSON=nlohmann::json;

static std::vector<F4> Render(ID3D11Device* d,ID3D11DeviceContext* c,Includes inc,
    UINT w,UINT h,int eye,bool bounded,bool pattern){
    const UINT textureWidth=eye<0?2*w:w,origin=eye<0?0:UINT(eye);
    std::vector<uint8_t> pixels(textureWidth*h);
    for(UINT y=0;y<h;++y)for(UINT x=0;x<textureWidth;++x){
        const UINT physical=eye<0?x/w:UINT(eye),local=x%w;
        pixels[y*textureWidth+x]=pattern?uint8_t(32+(local*3+y*7+physical*41)%192):uint8_t(physical?64:255);
    }
    D3D11_TEXTURE2D_DESC td{};td.Width=textureWidth;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{pixels.data(),textureWidth,0};Ptr<ID3D11Texture2D> texture;
    HR(d->CreateTexture2D(&td,&data,&texture),"R8 shadow image");Ptr<ID3D11ShaderResourceView> srv;
    HR(d->CreateShaderResourceView(texture.Get(),nullptr,&srv),"shadow SRV");
    const auto helper=Read((bounded?inc.overlay:inc.native)/"ScreenSpaceShadows/ScreenSpaceShadows.hlsli");
    const std::string psSource="#include \"Common/AFWCompactDomain.hlsli\"\n"+helper+"\n"
        "float4 main(float4 p:SV_Position):SV_Target { p.x -= "+std::to_string(origin)+
        "; return ScreenSpaceShadows::GetScreenSpaceShadow(p.xyz,0,0,0).xxxx; }";
    auto psCode=Compile(inc,psSource,eye,{{"VR","1"}},"ps_5_0");
    auto vsCode=Compile(inc,"float4 main(uint id:SV_VertexID):SV_Position {float2 uv=float2((id<<1)&2,id&2);return float4(uv*float2(2,-2)+float2(-1,1),0,1);}",-1,{},"vs_5_0");
    Ptr<ID3D11PixelShader> ps;Ptr<ID3D11VertexShader> vs;
    HR(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps),"shadow PS");
    HR(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"shadow VS");
    auto output=Tex(d,textureWidth+origin,h,1);Ptr<ID3D11RenderTargetView> rtv;
    HR(d->CreateRenderTargetView(output.texture.Get(),nullptr,&rtv),"shadow RTV");
    c->ClearState();auto rt=rtv.Get();c->OMSetRenderTargets(1,&rt,nullptr);
    D3D11_VIEWPORT vp{float(origin),0,float(textureWidth),float(h),0,1};c->RSSetViewports(1,&vp);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
    auto raw=srv.Get();c->PSSetShaderResources(45,1,&raw);c->Draw(3,0);
    auto padded=Readback(d,c,output);std::vector<F4> result(textureWidth*h);
    for(UINT y=0;y<h;++y)for(UINT x=0;x<textureWidth;++x)result[y*textureWidth+x]=padded[y*(textureWidth+origin)+x+origin];
    return result;
}

int main(int argc,char** argv)try{
    Check(argc==5,"hardware|warp native overlay report");const bool warp=std::string(argv[1])=="warp";
    Check(warp||std::string(argv[1])=="hardware","device");Includes inc;inc.native=argv[2];inc.overlay=argv[3];
    Ptr<ID3D11Device> d;Ptr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,warp?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c),"device");
    Ptr<ID3D11InfoQueue> info;HR(d.As(&info),"info");JSON cases=JSON::array();
    for(auto size:std::array<std::array<UINT,2>,3>{{{17,9},{18,10},{3647,23}}})for(bool pattern:{false,true}){
        const UINT w=size[0],h=size[1];auto native=Render(d.Get(),c.Get(),inc,w,h,-1,false,pattern);
        for(int eye=0;eye<2;++eye){
            auto control=Render(d.Get(),c.Get(),inc,w,h,eye,false,pattern);
            auto fixed=Render(d.Get(),c.Get(),inc,w,h,eye,true,pattern);UINT corrected=0,interior=0;
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){
                const UINT sx=std::min(x+1,w-1),sy=std::min(y+1,h-1);
                const auto byte=pattern?uint8_t(32+(sx*3+sy*7+eye*41)%192):uint8_t(eye?64:255);
                Near(fixed[y*w+x].x,byte/255.f,"bounded current-eye shadow");
                if(x+1<w&&y+1<h){Check(control[y*w+x].x==fixed[y*w+x].x,"interior unchanged");
                    Check(native[y*2*w+eye*w+x].x==fixed[y*w+x].x,"native interior match");++interior;}
                else {Check(control[y*w+x].x==0,"original out-of-range load returns zero");Check(fixed[y*w+x].x>0,"bounded edge retained");++corrected;}
            }
            if(eye==0&&!pattern){Near(native[w-1].x,64/255.f,"native cross-eye contamination");Near(fixed[w-1].x,1,"isolated eye edge");}
            cases.push_back({{"width",w},{"height",h},{"eye",eye},{"patterned",pattern},{"interiorExact",interior},{"outOfBoundsCorrected",corrected}});
        }
    }
    unsigned warnings=0;for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> data(n);auto m=reinterpret_cast<D3D11_MESSAGE*>(data.data());info->GetMessage(i,m,&n);
        if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::cerr<<m->pDescription<<'\n';}}
    Check(!warnings,"D3D warnings");std::ofstream(argv[4])<<JSON({{"passed",true},{"device",argv[1]},{"debugWarnings",warnings},{"nativeCrossEyeReadReproduced",true},{"cases",cases}}).dump(2);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
