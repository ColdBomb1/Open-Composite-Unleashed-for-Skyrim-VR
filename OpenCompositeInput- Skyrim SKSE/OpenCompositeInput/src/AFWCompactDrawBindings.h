#pragma once
#include "AFWCompactBindingScope.h"
#include "AFWCompactWaterInputs.h"
#include "AFWCompactInactiveInputs.h"

namespace afw_compact_trial {
// BindingScope snapshots all native SRVs and clears excluded slots. Material
// leases therefore save the *mapped* state, including null t1/t6. Restore
// those children before the outer scope restores the native draw state.
class DrawBindings {
    afw_compact_resources::BindingScope bindings_;
    WaterInputs::RefractionLease refraction_;
    InactiveMaterialLease inactive_;
    bool active_=false;
public:
    bool Begin(ID3D11DeviceContext* c,afw_compact_resources::Map& map,uint64_t generation,
        const afw_compact_resources::Inputs& inputs,const WaterInputs* water,
        ID3D11ShaderResourceView* refraction,unsigned eye,bool inactiveMaterial,afw_compact_resources::Map* sampled=nullptr){
        if(active_||!bindings_.Begin(c,map,generation,inputs,false,sampled))return false;
        active_=true;
        if(water&&!refraction_.Begin(c,*water,refraction,eye)){End();return false;}
        if(inactiveMaterial)inactive_.Begin(c);
        return true;
    }
    void End(){
        inactive_.End();refraction_.End();bindings_.End();active_=false;
    }
    ~DrawBindings(){End();}
    unsigned SampledSources()const{return bindings_.SampledSources();}
};
}
