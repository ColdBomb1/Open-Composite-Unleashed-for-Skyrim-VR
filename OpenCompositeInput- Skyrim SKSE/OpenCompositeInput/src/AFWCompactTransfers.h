#pragma once
#include "AFWCompactResourceMap.h"
#include "AFWNativeResourceObserver.h"

namespace afw_compact_resources {
enum class Transfer { Unrelated,Issued,Rejected,CPUReadback };
// Mirrors the original operation into owned companions. This never consumes or
// replaces the original call. The observer's recursion guard must remain active
// while calling it, exactly as it does for its existing capture callback.
inline Transfer MirrorTransfer(ID3D11DeviceContext* c,Map& map,const afw_native_resource::Operation& op){
    using K=afw_native_resource::Kind;
    if(op.kind==K::CommandList)return Transfer::Rejected; // bodies are not observed
    Ptr<ID3D11Resource> vr;if(op.view)op.view->GetResource(&vr);
    if(!map.Contains(op.destination)&&!map.Contains(op.source)&&!map.Contains(vr.Get()))return Transfer::Unrelated;
    Ptr<ID3D11Device> owner;if(c)c->GetDevice(&owner);
    if(!c||map.Busy()||owner.Get()!=map.Device()||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return Transfer::Rejected;
    if(op.kind==K::Map||op.kind==K::Unmap){
        // Native CPU consumers continue reading their native result during the
        // comparison. No owned data may be mistaken for a CPU upload here.
        Ptr<ID3D11Buffer> b;
        if(op.destination&&SUCCEEDED(op.destination->QueryInterface(IID_PPV_ARGS(&b)))){
            D3D11_BUFFER_DESC d{};b->GetDesc(&d);
            if(d.Usage==D3D11_USAGE_STAGING&&(d.CPUAccessFlags&D3D11_CPU_ACCESS_READ))return Transfer::CPUReadback;
        }
        return Transfer::Rejected;
    }
    if(op.kind==K::Copy)return (map.Copy(c,op.destination,op.source)||map.CopyBC6HBlocks(c,op.destination,op.source))?
        Transfer::Issued:Transfer::Rejected;
    if(op.kind==K::CopyRegion||op.kind==K::CopyRegion1){
        if(op.box||op.x||op.y||op.z||op.flags)return Transfer::Rejected;
        return map.CopySubresource(c,op.destination,op.subresource,op.source,op.sourceSubresource)?Transfer::Issued:Transfer::Rejected;
    }
    if(op.kind==K::Update||op.kind==K::Update1){
        Ptr<ID3D11Buffer> b;auto r=map.Resource(op.destination);
        if(op.box||op.flags||op.subresource||!op.data||!r||FAILED(r->QueryInterface(IID_PPV_ARGS(&b))))return Transfer::Rejected;
        D3D11_BUFFER_DESC desc{};b->GetDesc(&desc);if(desc.Usage!=D3D11_USAGE_DEFAULT)return Transfer::Rejected;
        c->UpdateSubresource(b.Get(),0,nullptr,op.data,op.rowPitch,op.depthPitch);return Transfer::Issued;
    }
    if(op.kind==K::ClearColor){
        Ptr<ID3D11RenderTargetView> native,mapped;
        if(!op.data||!op.view||FAILED(op.view->QueryInterface(IID_PPV_ARGS(&native)))||!map.Resolve(native.Get(),mapped))return Transfer::Rejected;
        c->ClearRenderTargetView(mapped.Get(),static_cast<const FLOAT*>(op.data));return Transfer::Issued;
    }
    if(op.kind==K::ClearUint||op.kind==K::ClearFloat){
        Ptr<ID3D11UnorderedAccessView> native,mapped;
        if(!op.data||!op.view||FAILED(op.view->QueryInterface(IID_PPV_ARGS(&native)))||!map.Resolve(native.Get(),mapped))return Transfer::Rejected;
        if(op.kind==K::ClearUint)c->ClearUnorderedAccessViewUint(mapped.Get(),static_cast<const UINT*>(op.data));
        else c->ClearUnorderedAccessViewFloat(mapped.Get(),static_cast<const FLOAT*>(op.data));
        return Transfer::Issued;
    }
    if(op.kind==K::ClearDepth){
        Ptr<ID3D11DepthStencilView> native,mapped;
        if(!op.data||!op.view||FAILED(op.view->QueryInterface(IID_PPV_ARGS(&native)))||!map.Resolve(native.Get(),mapped))return Transfer::Rejected;
        c->ClearDepthStencilView(mapped.Get(),op.flags,*static_cast<const FLOAT*>(op.data),UINT8(op.x));return Transfer::Issued;
    }
    if(op.kind==K::Mips){
        Ptr<ID3D11ShaderResourceView> native,mapped;
        if(!op.view||FAILED(op.view->QueryInterface(IID_PPV_ARGS(&native)))||!map.Resolve(native.Get(),mapped))return Transfer::Rejected;
        // Resolve can return a borrowed input. Only owned views may be written.
        if(!map.Contains(vr.Get()))return Transfer::Rejected;
        c->GenerateMips(mapped.Get());return Transfer::Issued;
    }
    if(op.kind==K::ClearView){
        if(!op.data||op.rectangleCount||!op.view)return Transfer::Rejected;
        Ptr<ID3D11DeviceContext1> c1;if(FAILED(c->QueryInterface(IID_PPV_ARGS(&c1))))return Transfer::Rejected;
        Ptr<ID3D11RenderTargetView> rt,mrt;Ptr<ID3D11UnorderedAccessView> u,mu;
        if(SUCCEEDED(op.view->QueryInterface(IID_PPV_ARGS(&rt)))&&map.Resolve(rt.Get(),mrt))c1->ClearView(mrt.Get(),static_cast<const FLOAT*>(op.data),nullptr,0);
        else if(SUCCEEDED(op.view->QueryInterface(IID_PPV_ARGS(&u)))&&map.Resolve(u.Get(),mu))c1->ClearView(mu.Get(),static_cast<const FLOAT*>(op.data),nullptr,0);
        else return Transfer::Rejected;
        return Transfer::Issued;
    }
    return Transfer::Rejected;
}
}
