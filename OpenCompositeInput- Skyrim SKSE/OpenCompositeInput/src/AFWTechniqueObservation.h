#pragma once
#include <cstdint>
#include <type_traits>

namespace afw_probe {
// Latest RETURNED BeginTechnique observation, not proof of a later draw's owner.
// Root capture code supplies frame/sequence association and resets that lease.
// Pointer values are identities only. The probe holds the actual pixel shader
// alive through its callback; a consumer must retain it for a longer lifetime.
struct TechniqueObservation {
    uint64_t contextIdentity=0,shaderObject=0,shaderVtable=0,boundPixelShader=0;
    uint32_t shaderType=UINT32_MAX,vertexDescriptor=0,pixelDescriptor=0;
    uint8_t skipPixelShader=0,result=0,vtableRead=0,typeRead=0;
    uint8_t nameRead=0,originalNameRead=0,nameTruncated=0,originalNameTruncated=0;
    char name[160]{},originalShaderName[160]{};
};
static_assert(sizeof(TechniqueObservation)<=512);
static_assert(std::is_trivially_copyable_v<TechniqueObservation>);
}
