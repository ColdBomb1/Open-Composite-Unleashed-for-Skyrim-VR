#pragma once
#include <map>
#include <string>
#include <vector>
// Test executable only. Timestamp each already-submitted world stage; no live
// hook, image transfer, per-stage wait or extra rendering is involved.
struct AFWStageQueries {
    ID3D11DeviceContext* context=nullptr;
    std::vector<Ptr<ID3D11Query>> queries;
    std::vector<std::string> names;
};
static AFWStageQueries* afwStageQueries=nullptr;
static void AFWDiagnosticMark(const char* name){
    if(!afwStageQueries)return;
    auto& q=*afwStageQueries;Check(q.names.size()<q.queries.size(),"world stage query bound");
    q.context->End(q.queries[q.names.size()].Get());q.names.push_back(name);
}
template<class Work>
static nlohmann::json AFWWorldStageCost(ID3D11Device* d,ID3D11DeviceContext* c,Work work){
    AFWStageQueries q;q.context=c;q.queries.resize(6*16);
    D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP,0};for(auto& p:q.queries)HR(d->CreateQuery(&desc,&p),"world stage timestamp");
    desc.Query=D3D11_QUERY_TIMESTAMP_DISJOINT;Ptr<ID3D11Query> disjoint;HR(d->CreateQuery(&desc,&disjoint),"world stage disjoint");
    for(UINT i=0;i<64;++i)work();
    c->Begin(disjoint.Get());afwStageQueries=&q;
    struct Reset{~Reset(){afwStageQueries=nullptr;}} reset;
    for(UINT i=0;i<16;++i)work();afwStageQueries=nullptr;c->End(disjoint.Get());c->Flush();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    auto get=[&](ID3D11Query* query,void* data,UINT size){HRESULT hr;
        while((hr=c->GetData(query,data,size,D3D11_ASYNC_GETDATA_DONOTFLUSH))==S_FALSE){
            Check(std::chrono::steady_clock::now()<deadline,"world stage timing timeout");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        HR(hr,"world stage timing result");};
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT info{};get(disjoint.Get(),&info,sizeof(info));Check(!info.Disjoint&&info.Frequency,"world stage frequency");
    Check(q.names.size()==q.queries.size(),"world stage count");
    std::map<std::string,std::vector<double>> samples;UINT64 previous=0;
    for(size_t i=0;i<q.names.size();++i){UINT64 now=0;get(q.queries[i].Get(),&now,sizeof(now));
        if(q.names[i]!="begin_world")samples[q.names[i]].push_back(double(now-previous)*1000/info.Frequency);previous=now;}
    nlohmann::json result;
    for(auto& [name,values]:samples){std::sort(values.begin(),values.end());result[name]={{"medianMs",values[values.size()/2]},{"samples",values}};}
    return result;
}
