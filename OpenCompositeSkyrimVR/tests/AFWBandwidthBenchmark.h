#pragma once
#include <algorithm>
#include <array>
#include <vector>
#include <iostream>
#include <wrl/client.h>
// Offline fixture only. These blocking query reads never run in Skyrim.
template<class Work> void BandwidthBenchmark(ID3D11Device* d,ID3D11DeviceContext* c,const char* label,Work work,bool reportSamples=false){
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Query> disjoint,begin,end;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};HR(d->CreateQuery(&q,&disjoint));
    q.Query=D3D11_QUERY_TIMESTAMP;HR(d->CreateQuery(&q,&begin));HR(d->CreateQuery(&q,&end));
    std::array<std::vector<double>,2> times;
    work(false);work(true);
    for(unsigned phase=0;phase<4;++phase)for(unsigned sample=0;sample<12;++sample){
        const bool optimized=phase==1||phase==2;
        c->Begin(disjoint.Get());c->End(begin.Get());
        for(unsigned repeat=0;repeat<8;++repeat)work(optimized);
        c->End(end.Get());c->End(disjoint.Get());c->Flush();
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT f{};HRESULT hr;
        while((hr=c->GetData(disjoint.Get(),&f,sizeof(f),0))==S_FALSE)Sleep(1);HR(hr);
        UINT64 a=0,b=0;HR(c->GetData(begin.Get(),&a,sizeof(a),0));HR(c->GetData(end.Get(),&b,sizeof(b),0));
        Check(!f.Disjoint&&f.Frequency&&b>=a,"invalid offline GPU timing");
        const auto ms=double(b-a)*1000/f.Frequency/8;
        times[optimized].push_back(ms);
        if(reportSamples)std::cout<<"SAMPLE "<<label<<" phase="<<phase<<" sample="<<sample<<" gpuMs="<<ms<<"\n";
    }
    for(auto& values:times)std::sort(values.begin(),values.end());
    const auto median=[](const auto& v){return (v[v.size()/2-1]+v[v.size()/2])/2;};
    const auto oldMs=median(times[0]),newMs=median(times[1]);
    std::cout<<"BENCH "<<label<<" baselineMedianMs="<<oldMs<<" optimizedMedianMs="<<newMs<<" savedMs="<<oldMs-newMs
        <<" samplesPerMode="<<times[0].size()<<" standalone_fixture=1 not_game_fps=1\n";
}
