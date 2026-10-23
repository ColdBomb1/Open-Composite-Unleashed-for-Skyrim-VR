#pragma once
#include <nlohmann/json.hpp>
#include <chrono>
#include <thread>
// Test-only bounded timing. All queries and resources exist before measurement.
// Queue batches before waiting; never clone a scene or retain command resources.
template<class Work>
static nlohmann::json GpuCost(ID3D11Device* d,ID3D11DeviceContext* c,Work work,UINT iterations=8,UINT samples=9){
    using Clock=std::chrono::steady_clock;
    Check(iterations>0&&iterations<=32&&samples>0&&samples<=16,"bounded timing configuration");
    struct Sample{Ptr<ID3D11Query> disjoint,begin,end;double cpuMs=0;};std::vector<Sample> q(samples);
    for(auto& s:q){D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT,0};HR(d->CreateQuery(&desc,&s.disjoint),"disjoint query");
        desc.Query=D3D11_QUERY_TIMESTAMP;HR(d->CreateQuery(&desc,&s.begin),"begin query");HR(d->CreateQuery(&desc,&s.end),"end query");}
    for(UINT i=0;i<iterations*4;++i)work();
    for(auto& s:q){const auto start=Clock::now();c->Begin(s.disjoint.Get());c->End(s.begin.Get());
        for(UINT i=0;i<iterations;++i)work();c->End(s.end.Get());c->End(s.disjoint.Get());
        s.cpuMs=std::chrono::duration<double,std::milli>(Clock::now()-start).count()/iterations;}
    c->Flush();nlohmann::json rows=nlohmann::json::array();std::vector<double> elapsed;
    const auto deadline=Clock::now()+std::chrono::seconds(30);
    auto get=[&](ID3D11Query* query,void* data,UINT size){HRESULT hr;
        while((hr=c->GetData(query,data,size,D3D11_ASYNC_GETDATA_DONOTFLUSH))==S_FALSE){
            Check(Clock::now()<deadline,"GPU timing timeout");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        HR(hr,"GPU timing result");};
    for(auto& s:q){D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};UINT64 begin=0,end=0;
        get(s.disjoint.Get(),&dj,sizeof(dj));get(s.begin.Get(),&begin,sizeof(begin));get(s.end.Get(),&end,sizeof(end));
        Check(!dj.Disjoint&&dj.Frequency&&end>=begin,"invalid or disjoint GPU timing");
        const double ms=double(end-begin)*1000/dj.Frequency/iterations;elapsed.push_back(ms);
        rows.push_back({{"gpuIntervalMs",ms},{"cpuEnqueueMs",s.cpuMs}});}
    std::sort(elapsed.begin(),elapsed.end());return {{"samples",rows},{"iterationsPerSample",iterations},{"warmupIterations",iterations*4},
        {"minimumMs",elapsed.front()},{"medianMs",elapsed[elapsed.size()/2]},{"maximumMs",elapsed.back()},
        {"scope","frozen component GPU interval; excludes allocations, uploads, readbacks and the game renderer"},
        {"wholeFramePerformance",false},{"deviceDebugLayer",bool(d->GetCreationFlags()&D3D11_CREATE_DEVICE_DEBUG)}};
}
