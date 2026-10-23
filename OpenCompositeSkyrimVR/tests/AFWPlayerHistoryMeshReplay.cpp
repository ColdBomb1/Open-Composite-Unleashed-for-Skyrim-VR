// Offline surface reconstruction after source-only CPU motion inference.
// Intentionally does not claim a GPU motion implementation or runtime speed.
#define AFW_FINISHED_EYE_HELPERS_ONLY
#include "AFWFinishedEyeReplay.cpp"

int main(int argc,char** argv)try {
    Check(argc==5,"usage: candidate-surfaces output mesh.hlsl hardware|warp");
    fs::path input=argv[1],output=argv[2];Check(!fs::exists(output),"output exists");fs::create_directories(output);
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;D3D_FEATURE_LEVEL level;
    HR(D3D11CreateDevice(nullptr,std::string(argv[4])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,
        nullptr,D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&dev,&level,&ctx));
    ComPtr<ID3D11InfoQueue> messages;HR(dev.As(&messages));
    auto code=std::string("#define AFW_PLAYER_MESH\n")+Read(argv[3])+Read(fs::path(argv[3]).parent_path()/"gather.hlsl");
    unsigned cases=0;
    for(const auto& item:fs::directory_iterator(input)){
        const auto dir=item.path();if(!fs::exists(dir/"projected-player.afw"))continue;
        auto params=Read(dir/"source-inputs-history-params.bin");MeshParams p;
        Check(params.size()==sizeof(p),"bad params");memcpy(&p,params.data(),sizeof(p));p.historical=1;p.adaptive=0;
        auto d=Load(dir/"history-depth.afw"),c=Load(dir/"history-color.afw"),m=Load(dir/"history-player-mask.afw"),positions=Load(dir/"projected-player.afw");
        Check(d.h.width==p.sourceWidth&&d.h.height==p.sourceHeight&&d.h.format==DXGI_FORMAT_R32_FLOAT,"depth grid/format");
        Check(c.h.width==p.sourceWidth&&c.h.height==p.sourceHeight&&c.h.format==DXGI_FORMAT_R8G8B8A8_UNORM,"color grid/format");
        Check(m.h.width==p.sourceWidth&&m.h.height==p.sourceHeight&&m.h.format==DXGI_FORMAT_R8_UINT,"mask grid/format");
        Check(positions.h.width==p.sourceWidth&&positions.h.height==p.sourceHeight&&positions.h.format==DXGI_FORMAT_R32G32B32A32_FLOAT,"fitted grid/format");
        auto zero=MeshImage(p.sourceWidth,p.sourceHeight,DXGI_FORMAT_R32G32_FLOAT,8);
        auto eye=Upload(dev.Get(),d,c,m,zero,zero);
        auto fit=Make(dev.Get(),p.sourceWidth,p.sourceHeight,DXGI_FORMAT_R32G32B32A32_FLOAT,&positions);
        FinishedEyeWarp warp(dev.Get(),ctx.Get(),p.width,p.height,code,p.sourceWidth,p.sourceHeight);
        auto* fitSRV=fit.srv.Get();ctx->CSSetShaderResources(12,1,&fitSRV);ctx->VSSetShaderResources(12,1,&fitSRV);ctx->PSSetShaderResources(12,1,&fitSRV);
        warp.Render(p,eye,warp.history);
        auto dest=output/dir.filename();fs::create_directories(dest);
        Save(dest/"player-color.afw",Readback(dev.Get(),ctx.Get(),warp.history.color,4));
        auto depth=Readback(dev.Get(),ctx.Get(),warp.history.depth,4);
        // The resource is typeless for SRV/DSV binding; stored samples are f32.
        depth.h.format=DXGI_FORMAT_R32_FLOAT;Save(dest/"player-depth.afw",depth);
        ctx->ClearState();++cases;std::cout<<"PLAYER "<<dir.filename().string()<<" currentTargetNativeInputs=0\n";
    }
    Check(cases>0,"no candidate surfaces");ctx->ClearState();ctx->Flush();
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T bytes=0;HR(messages->GetMessage(i,nullptr,&bytes));std::vector<char> storage(bytes);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(storage.data());HR(messages->GetMessage(i,m,&bytes));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS cases="<<cases<<" currentTargetNativeInputs=0 deployed=0 cpuMotionFit=1 performanceRepresentative=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
