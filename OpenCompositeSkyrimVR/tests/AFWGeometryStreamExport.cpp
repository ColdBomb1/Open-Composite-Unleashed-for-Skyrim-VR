// Exercise the runtime arena's stereo append layout against original geometry.
// Creates a synthetic V102-format capture for testing the captured-stream reader.
#define AFW_HAND_GEOMETRY_HELPERS_ONLY
#include "AFWHandGeometryReplay.cpp"
int main(int argc,char** argv)try{
    Check(argc==4,"usage: geometry new-output hardware|warp");const fs::path root=argv[1],out=argv[2];
    Check(!fs::exists(out),"output exists");fs::create_directories(out/"shaders");
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> c;
    HR(D3D11CreateDevice(nullptr,std::string(argv[3])=="warp"?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_DEBUG,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));ComPtr<ID3D11InfoQueue> messages;HR(d.As(&messages));
    afw_geometry::Stream stream;
    for(UINT sample=1;sample<=8;++sample){
        const auto stem="sample-"+std::to_string(sample);Meta meta(root/(stem+".txt"));UINT width=UINT(std::stoul(meta.One("width")));
        stream.Begin(c.Get());D3D11_QUERY_DESC q{D3D11_QUERY_SO_STATISTICS,0};ComPtr<ID3D11Query> query;HR(d->CreateQuery(&q,&query));c->Begin(query.Get());
        std::ostringstream records;
        for(UINT i=1;i<=std::stoul(meta.One("draws"));++i){
            Draw draw(d.Get(),root,sample,i,meta,out/"shaders");c->ClearState();draw.Bind(c.Get(),-1,width);
            auto first=stream.BeginDraw(draw.vs.Get(),draw.vertexCode.data(),draw.vertexCode.size(),draw.count,2);
            c->DrawIndexedInstanced(draw.count,2,draw.start,draw.base,0);stream.EndDraw();
            records<<"draw"<<i<<"_stream="<<first<<','<<draw.count<<",2\n";
        }
        c->End(query.Get());D3D11_QUERY_DATA_SO_STATISTICS stats{};HRESULT hr;
        do{hr=c->GetData(query.Get(),&stats,sizeof(stats),0);}while(hr==S_FALSE);HR(hr);
        Check(stats.NumPrimitivesWritten*3==stream.Count()&&stats.PrimitivesStorageNeeded==stats.NumPrimitivesWritten,"stereo stream overflow/missing draw");
        c->ClearState();D3D11_BUFFER_DESC bd{};stream.Vertices()->GetDesc(&bd);bd.BindFlags=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;HR(d->CreateBuffer(&bd,nullptr,&staging));c->CopyResource(staging.Get(),stream.Vertices());D3D11_MAPPED_SUBRESOURCE mapped{};
        HR(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));std::ofstream file(out/(stem+"-stream-vertices.bin"),std::ios::binary);
        file.write(static_cast<const char*>(mapped.pData),stream.Count()*32);c->Unmap(staging.Get(),0);Check(bool(file),"stream export write");
        auto original=Read(root/(stem+".txt"));std::string text(original.begin(),original.end());
        auto at=text.find("hand_geometry_version=101");Check(at!=std::string::npos,"original version");text.replace(at,25,"hand_geometry_version=102");
        std::ofstream metadata(out/(stem+".txt"));metadata<<text<<'\n'<<records.str()<<"retained_original_vertices=1\nstream_original_rasterization=1\nstream_gpu_overflow=0\nstream_stride=32\n"
            <<"stream_vertices="<<stream.Count()<<"\nstream_gpu_vertices="<<stream.Count()<<"\noffline_export_not_live=1\n";
        std::cout<<"sample "<<sample<<" vertices="<<stream.Count()<<"\n";
    }
    // Original metadata/inputs are immutable references. Only the generated
    // stream planes and sample records are new; never overwrite a hard link.
    for(auto& entry:fs::directory_iterator(root))if(entry.is_regular_file()&&!fs::exists(out/entry.path().filename()))
        fs::create_hard_link(entry.path(),out/entry.path().filename());
    c->ClearState();c->Flush();
    for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T bytes=0;HR(messages->GetMessage(i,nullptr,&bytes));Bytes b(bytes);
        auto* m=reinterpret_cast<D3D11_MESSAGE*>(b.data());HR(messages->GetMessage(i,m,&bytes));Check(m->Severity>D3D11_MESSAGE_SEVERITY_WARNING,m->pDescription);}
    std::cout<<"PASS stereo stream export; no D3D warnings; offline only\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
