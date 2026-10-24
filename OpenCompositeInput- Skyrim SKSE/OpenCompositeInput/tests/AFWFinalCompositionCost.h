#pragma once
// Frozen final composition: old two-dispatch path versus direct atlas output.
static JSON FinalCompositionCost(ID3D11Device* d,ID3D11DeviceContext* c,const JSON& job){
    const UINT w=job.at("width"),h=job.at("height");Check(w>=2&&w<=8192&&h>=2&&h<=8192,"final dimensions");
    const auto& m=job.at("candidatePrograms");
    std::vector<uint8_t> worldBytes(size_t(w)*h*4),zs(worldBytes.size()),confidence(size_t(w)*h),mask(confidence.size()),pixels(worldBytes.size());
    if(job.contains("worldColor")){
        worldBytes=Load(job.at("worldColor"));zs=Load(job.at("worldDepth"));confidence=Load(job.at("confidence"));
        mask=Load(job.at("playerMask"));pixels=Load(job.at("sourceColor"));
    }else for(UINT p=0;p<w*h;++p){
        const uint32_t rgba=p*2654435761u;memcpy(worldBytes.data()+size_t(p)*4,&rgba,4);
        worldBytes[p*4+3]=p%9?255:0;float z=p%23==0?1.f:.8f;memcpy(zs.data()+size_t(p)*4,&z,4);
        confidence[p]=uint8_t(p*31);mask[p]=p%13==0;memcpy(pixels.data()+size_t(p)*4,&rgba,4);
    }
    Check(worldBytes.size()==size_t(w)*h*4&&zs.size()==worldBytes.size()&&pixels.size()==worldBytes.size()&&mask.size()==size_t(w)*h&&confidence.size()==mask.size(),"final inputs");
    std::vector<uint8_t> playerZs(size_t(w)*h*4),uiBytes(worldBytes.size());
    for(UINT p=0;p<w*h;++p){
        float z=mask[p]?(p%17?.1f:.9f):1.f;memcpy(playerZs.data()+size_t(p)*4,&z,4);
        pixels[p*4+3]=mask[p]&&p%5?255:0;
        for(UINT k=0;k<4;++k)uiBytes[p*4+k]=uint8_t((p*37+k*71)^(p>>5));
        if(p%8==0){uiBytes[p*4]=uiBytes[p*4+1]=uiBytes[p*4+2]=0;uiBytes[p*4+3]=255;}
    }
    auto world=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,worldBytes),depth=Image(d,w,h,DXGI_FORMAT_R32_FLOAT,zs);
    auto edge=Image(d,w,h,DXGI_FORMAT_R8_UNORM,confidence,1),player=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,pixels);
    auto playerDepth=Image(d,w,h,DXGI_FORMAT_R32_FLOAT,playerZs),ui=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,uiBytes);
    auto intermediate=Image(d,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{}),unusedDepth=Image(d,w,h,DXGI_FORMAT_R32_FLOAT,{});
    std::array<fw::Plane,2> output{Image(d,2*w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{}),Image(d,2*w,h,DXGI_FORMAT_R8G8B8A8_UNORM,{})};
    afw_finished_player::Background background;const auto base=Load(m.at("background")),guided=Load(m.at("edgeBackground"));
    Check(background.Prepare(d,{base.data(),base.size()},w,h,{guided.data(),guided.size()}),"final background");
    const fw::EdgeEvidence support{edge.srv.Get()};background.Execute(c,world.srv.Get(),depth.srv.Get(),&support);c->ClearState();
    std::array<Ptr<ID3D11ComputeShader>,3> shader;
    const char* names[]{"edgeCompose","uiComposePacked","finalComposePacked"};
    for(UINT i=0;i<3;++i){const auto code=Load(m.at(names[i]));HR(d->CreateComputeShader(code.data(),code.size(),nullptr,&shader[i]),"final shader");}
    struct PackedCrop{afw_finished_player::Crop crop;UINT uiSourceX,outputX,pad[2];};
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(PackedCrop);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Ptr<ID3D11Buffer> cb;HR(d->CreateBuffer(&bd,nullptr,&cb),"final constants");bd.ByteWidth=16;
    Ptr<ID3D11Buffer> origin;HR(d->CreateBuffer(&bd,nullptr,&origin),"final origin");
    JSON results=JSON::array();
    for(UINT eye=0;eye<2;++eye){
        const PackedCrop crop{{0,0,w,h,w,eye,0,1},0,eye*w,{0,0}};const UINT target[]{0,eye*w,w,h};
        c->UpdateSubresource(cb.Get(),0,nullptr,&crop,0,0);c->UpdateSubresource(origin.Get(),0,nullptr,target,0,0);
        const float sentinel[]{17.f/255,83.f/255,149.f/255,211.f/255};
        for(auto& plane:output)c->ClearUnorderedAccessViewFloat(plane.uav.Get(),sentinel);
        auto run=[&](UINT candidate){
            c->ClearState();ID3D11ShaderResourceView* inputs[]{world.srv.Get(),depth.srv.Get(),player.srv.Get(),playerDepth.srv.Get(),candidate?ui.srv.Get():nullptr};
            c->CSSetShaderResources(0,5,inputs);background.Bind(c);auto* ev=edge.srv.Get();c->CSSetShaderResources(12,1,&ev);
            ID3D11UnorderedAccessView* targets[]{candidate?output[1].uav.Get():intermediate.uav.Get(),candidate?nullptr:unusedDepth.uav.Get()};
            c->CSSetUnorderedAccessViews(0,2,targets,nullptr);c->CSSetConstantBuffers(0,1,cb.GetAddressOf());
            c->CSSetShader(shader[candidate?2:0].Get(),nullptr,0);c->Dispatch((w+7)/8,(h+7)/8,1);c->ClearState();
            if(!candidate){ID3D11ShaderResourceView* sources[]{intermediate.srv.Get(),ui.srv.Get()};c->CSSetShaderResources(0,2,sources);
                c->CSSetUnorderedAccessViews(0,1,output[0].uav.GetAddressOf(),nullptr);c->CSSetConstantBuffers(0,1,origin.GetAddressOf());
                c->CSSetShader(shader[1].Get(),nullptr,0);c->Dispatch((w+7)/8,(h+7)/8,1);c->ClearState();}
        };
        run(0);run(1);std::vector<uint8_t> expected,actual;Digest(d,c,&output[0],&expected);Digest(d,c,&output[1],&actual);
        uint64_t changed=0;UINT maxDifference=0;for(size_t p=0;p<actual.size();++p){auto delta=UINT(std::abs(int(expected[p])-int(actual[p])));changed+=delta!=0;maxDifference=std::max(delta,maxDifference);}
        if(changed){std::vector<uint8_t> mid;Digest(d,c,&intermediate,&mid);std::cerr<<"changed="<<changed<<" max="<<maxDifference<<" eye="<<eye<<'\n';
            for(size_t p=0,n=0;p<actual.size()&&n<12;++p)if(actual[p]!=expected[p]){size_t pixel=p/4;size_t local=(pixel/(2*w)*w+pixel%(2*w)-eye*w)*4;
                std::cerr<<p<<": "<<UINT(expected[p])<<" -> "<<UINT(actual[p])<<" intermediate="<<UINT(mid[local+p%4])<<" UI="<<UINT(uiBytes[local+p%4])<<" transmission="<<UINT(uiBytes[local+3])<<'\n';++n;}}
        Check(maxDifference<=1,"fused final exceeds one UNORM code");
        for(size_t p=3;p<actual.size();p+=4)Check(expected[p]==actual[p],"final alpha changed");
        for(UINT y=0;y<h;++y)for(UINT x=(1-eye)*w;x<(2-eye)*w;++x){const size_t p=(size_t(y)*2*w+x)*4;
            Check(actual[p]==17&&actual[p+1]==83&&actual[p+2]==149&&actual[p+3]==211,"final partner changed");}
        JSON timing=JSON::array();if(job.value("benchmark",false))for(UINT i:{0u,1u,1u,0u})
            timing.push_back({{"candidate",bool(i)},{"timing",GpuCost(d,c,[&]{run(i);},16,9)}});
        const auto stable=Digest(d,c,&output[1]);run(1);Check(stable==Digest(d,c,&output[1]),"final outputs changed after timing");
        results.push_back({{"eye",eye},{"pixelsExact",!changed},{"alphaExact",true},{"partnerUntouched",true},{"changedComponents",changed},{"maxDifference",maxDifference},
            {"meanCodeDifference",double(changed)/(uint64_t(w)*h*4)},{"timing",timing}});
    }
    const auto warnings=DebugWarnings(d);Check(!warnings,"final composition debug warnings");
    return {{"passed",true},{"debugWarnings",warnings},{"results",results},{"width",w},{"height",h},
        {"scope","final composition of frozen world and synthetic player/UI only; excludes native rendering, world reconstruction and player raster"}};
}
