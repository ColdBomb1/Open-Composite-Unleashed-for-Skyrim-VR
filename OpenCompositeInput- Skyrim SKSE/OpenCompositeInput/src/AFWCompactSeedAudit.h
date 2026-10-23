#pragma once
#include "AFWCompactSceneInputs.h"

namespace afw_compact_trial {
// CPU-only accounting of successful native-to-compact imports. Retained COM
// references prevent allocation-address reuse from merging unrelated images.
// These are copy payloads and binding occurrences, never GPU timings or savings.
class NativeSeedAudit {
    struct Entry { Ptr<ID3D11Texture2D> native; JSON row; };
    std::vector<Entry> entries_;
    uint64_t batches_=0,unrecorded_=0,omittedBindings_=0;
public:
    void Reset(){entries_.clear();batches_=unrecorded_=omittedBindings_=0;}
    void Record(ID3D11Texture2D* native,ID3D11Texture2D* compact,const JSON& reads,
                const char* domain,unsigned draw){
        ++batches_;
        if(!native||!compact){++unrecorded_;return;}
        auto found=std::find_if(entries_.begin(),entries_.end(),[&](const auto& e){return e.native.Get()==native;});
        if(found==entries_.end()){
            if(entries_.size()>=64){++unrecorded_;return;}
            D3D11_TEXTURE2D_DESC n{},c{};native->GetDesc(&n);compact->GetDesc(&c);
            entries_.push_back({native,{{"image",entries_.size()},{"nativeExtent",{n.Width,n.Height}},
                {"compactExtent",{c.Width,c.Height}},{"format",unsigned(n.Format)},
                {"logicalBytesPerBatch",uint64_t(c.Width)*c.Height*afw_native_mirror::ImageComparison::Bytes(c.Format)*2},
                {"batches",0u},{"firstDraw",draw},{"lastDraw",draw},{"domains",JSON::object()},{"bindings",JSON::array()}}});
            found=std::prev(entries_.end());
        }
        auto& row=found->row;row["batches"]=row["batches"].get<unsigned>()+1;row["lastDraw"]=draw;
        row["domains"][domain]=row["domains"].value(domain,0u)+1;
        for(const auto& read:reads){
            auto& bindings=row["bindings"];
            auto b=std::find_if(bindings.begin(),bindings.end(),[&](const auto& v){return v["input"]==read;});
            if(b!=bindings.end())(*b)["batches"]=(*b)["batches"].template get<unsigned>()+1;
            else if(bindings.size()<64)bindings.push_back({{"input",read},{"batches",1}});
            else ++omittedBindings_;
        }
    }
    JSON Report()const{
        JSON images=JSON::array();uint64_t payload=0;
        for(const auto& e:entries_){images.push_back(e.row);payload+=e.row["logicalBytesPerBatch"].get<uint64_t>()*e.row["batches"].get<uint64_t>();}
        return {{"batches",batches_},{"images",images},{"unrecordedBatches",unrecorded_},
            {"omittedBindingOccurrences",omittedBindings_},{"logicalCopiedBytes",payload},
            {"scope","successful two-eye import payloads; excludes bridge copies; not timings or savings"}};
    }
};
}
