#pragma once
#include <d3d11.h>
#include <cstdint>

namespace afw_late_color {
// AFW*.request is reserved for exclusive rendering experiments. This observer
// needs normal native hands/history to remain active, including before Tick.
inline constexpr char Request[]="NativeLateColorCapture.request";
// Capture identities only. No shader replacement is authorized by these tags.
inline constexpr GUID IdentityId={0x870bdd45,0x318a,0x4b6e,{0x98,0xd3,0x53,0x47,0x16,0xa5,0xc0,0x01}};
inline constexpr GUID BytecodeId={0x870bdd45,0x318a,0x4b6e,{0x98,0xd3,0x53,0x47,0x16,0xa5,0xc0,0x02}};
inline void Tag(ID3D11PixelShader* shader,const void* data,SIZE_T size) {
    if(!shader||!data||(size!=17500&&size!=1824))return;
    uint64_t h=14695981039346656037ull;
    for(SIZE_T i=0;i<size;++i){h^=static_cast<const uint8_t*>(data)[i];h*=1099511628211ull;}
    const uint32_t id=size==17500&&h==0x4600fef67cc7e78eull?1:
        size==1824&&h==0xb2b3e403d58d82ddull?2:0;
    if(id&&SUCCEEDED(shader->SetPrivateData(BytecodeId,UINT(size),data)))
        shader->SetPrivateData(IdentityId,sizeof(id),&id);
}
inline uint32_t Identity(ID3D11PixelShader* shader){
    uint32_t id=0;UINT bytes=sizeof(id);
    return shader&&SUCCEEDED(shader->GetPrivateData(IdentityId,&bytes,&id))&&bytes==sizeof(id)?id:0;
}
inline void TagVertex(ID3D11VertexShader* shader,const void* data,SIZE_T size){
    if(!shader||!data||size!=624)return;
    uint64_t h=14695981039346656037ull;
    for(SIZE_T i=0;i<size;++i){h^=static_cast<const uint8_t*>(data)[i];h*=1099511628211ull;}
    if(h==0x80ec4aa4fae123f6ull)shader->SetPrivateData(BytecodeId,UINT(size),data);
}
}
