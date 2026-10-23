// Offline feasibility: capture the real draw's animated vertices on the GPU,
// then construct the partner with a small replacement VS and finished color.
#include "../../OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWGeometryStream.h"
struct HandGeometryStreamReplay {
    struct Item {
        ComPtr<ID3D11Buffer> vertices,params;UINT count,offset;
        std::array<float,24> transforms{};
        ComPtr<ID3D11RasterizerState> raster;D3D11_RASTERIZER_DESC rasterDesc{};D3D11_VIEWPORT viewport{};
    };
    std::vector<Item> items;
    bool mergeDraws=true;
    UINT sourceDraws=0,lastProjectionDraws=0;
    afw_geometry::Stream stream;
    ComPtr<ID3D11Buffer> captured;
    ComPtr<ID3D11VertexShader> shader;ComPtr<ID3D11InputLayout> layout;
    HandGeometryStreamReplay(ID3D11Device* d,const fs::path& path,bool merge=true):mergeDraws(merge){
        ComPtr<ID3DBlob> blob,errors;auto hr=D3DCompileFromFile(path.c_str(),nullptr,nullptr,"Main","vs_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&errors);
        if(FAILED(hr)&&errors)throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));HR(hr);
        HR(d->CreateVertexShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
        const D3D11_INPUT_ELEMENT_DESC elements[]{
            {"POSITION",1,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"POSITION",2,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}};
        HR(d->CreateInputLayout(elements,2,blob->GetBufferPointer(),blob->GetBufferSize(),&layout));
    }
    void Capture(ID3D11Device* d,ID3D11DeviceContext* c,Draw& draw,UINT sourceEye,UINT width){
        c->ClearState();Check(draw.count>0&&draw.count%3==0&&draw.count<(16*1024*1024)/32,"stream count/budget");
        if(items.empty())stream.Begin(c);
        Item item;item.count=draw.count;item.vertices=stream.Vertices();draw.Bind(c,sourceEye,width);
        item.offset=stream.BeginDraw(draw.vs.Get(),draw.vertexCode.data(),draw.vertexCode.size(),draw.count,1)*32;
        D3D11_QUERY_DESC q{D3D11_QUERY_SO_STATISTICS,0};ComPtr<ID3D11Query> query;HR(d->CreateQuery(&q,&query));
        c->Begin(query.Get());c->DrawIndexedInstanced(draw.count,1,draw.start,draw.base,0);c->End(query.Get());stream.EndDraw();c->ClearState();
        D3D11_QUERY_DATA_SO_STATISTICS stats{};HRESULT result;
        do{result=c->GetData(query.Get(),&stats,sizeof(stats),0);}while(result==S_FALSE);HR(result);
        Check(stats.NumPrimitivesWritten==draw.count/3&&stats.PrimitivesStorageNeeded==stats.NumPrimitivesWritten,"stream geometry incomplete/overflow");
        SetParams(d,draw,sourceEye,item);Append(draw,std::move(item));
    }
    void SetParams(ID3D11Device* d,const Draw& draw,UINT sourceEye,Item& item){
        Check(draw.frameConstants.size()>=1344,"stream needs audited per-frame origins and VP");
        const auto* frame=reinterpret_cast<const float*>(draw.frameConstants.data());const UINT targetEye=1-sourceEye;
        std::array<float,24> params{};memcpy(params.data(),frame+64+targetEye*16,64);
        for(UINT axis=0;axis<3;++axis){params[16+axis]=frame[320+sourceEye*4+axis]-frame[320+targetEye*4+axis];
            params[20+axis]=frame[328+sourceEye*4+axis]-frame[328+targetEye*4+axis];}
        item.transforms=params;
        if(!items.empty()&&!memcmp(items.back().transforms.data(),params.data(),sizeof(params)))item.params=items.back().params;
        else {Bytes bytes(sizeof(params));memcpy(bytes.data(),params.data(),bytes.size());item.params=Buffer(d,bytes,D3D11_BIND_CONSTANT_BUFFER);}
    }
    void Append(const Draw& draw,Item item){
        ++sourceDraws;item.raster=draw.raster;item.raster->GetDesc(&item.rasterDesc);item.viewport=draw.viewport;
        if(mergeDraws&&!items.empty()){
            auto& previous=items.back();
            // Single-eye source draws append contiguous triangle lists. Merge
            // only identical projection/raster contracts; never reorder across
            // a state boundary or consume the other eye in a stereo capture.
            if(previous.vertices==item.vertices&&uint64_t(previous.offset)+uint64_t(previous.count)*32==item.offset&&
               previous.params==item.params&&!memcmp(&previous.rasterDesc,&item.rasterDesc,sizeof(item.rasterDesc))&&
               !memcmp(&previous.viewport,&item.viewport,sizeof(item.viewport))){previous.count+=item.count;return;}
        }
        items.push_back(std::move(item));
    }
    void LoadCaptured(ID3D11Device* d,const fs::path& root,UINT sample,const Meta& meta,const std::vector<Draw>& batch,UINT sourceEye){
        Check(items.empty()&&meta.One("hand_geometry_version")=="102"&&meta.One("retained_original_vertices")=="1"&&
            meta.One("stream_original_rasterization")=="1"&&meta.One("stream_gpu_overflow")=="0"&&meta.One("stream_stride")=="32","missing live stream proof");
        const auto total=std::stoul(meta.One("stream_vertices"));Check(total&&total<=afw_geometry::Stream::DefaultCapacity&&total==std::stoul(meta.One("stream_gpu_vertices")),"GPU stream count mismatch");
        auto data=Read(root/("sample-"+std::to_string(sample)+"-stream-vertices.bin"));Check(uint64_t(total)*32<=data.size(),"short live stream");
        captured=Buffer(d,data,D3D11_BIND_VERTEX_BUFFER);UINT expected=0;
        for(size_t i=0;i<batch.size();++i){auto record=meta.Numbers("draw"+std::to_string(i+1)+"_stream");const auto& draw=batch[i];
            Check(record.size()==3&&record[0]==expected&&record[1]==draw.count&&record[2]==2,"live stream requires original stereo instances");
            Check(expected<=total&&draw.count&&draw.count%3==0&&uint64_t(draw.count)*2<=total-expected,"live stream draw bounds");
            Item item;item.count=draw.count;item.offset=(expected+sourceEye*draw.count)*32;item.vertices=captured;
            SetParams(d,draw,sourceEye,item);Append(draw,std::move(item));expected+=draw.count*2;
        }
        Check(expected==total,"live stream has unaccounted vertices");
    }
    void Replay(ID3D11DeviceContext* c,const std::vector<Draw>& batch,UINT eye,UINT width){
        Check(sourceDraws==batch.size(),"stream batch mismatch");c->GSSetShader(nullptr,nullptr,0);lastProjectionDraws=UINT(items.size());
        c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(shader.Get(),nullptr,0);
        for(size_t i=0;i<items.size();++i){auto& item=items[i];const UINT stride=32;
            c->IASetVertexBuffers(0,1,item.vertices.GetAddressOf(),&stride,&item.offset);c->VSSetConstantBuffers(0,1,item.params.GetAddressOf());
            c->RSSetState(item.raster.Get());auto vp=item.viewport;vp.TopLeftX=0;vp.Width=float(width);c->RSSetViewports(1,&vp);
            c->Draw(item.count,0);}
        items.clear();sourceDraws=0;
    }
};
