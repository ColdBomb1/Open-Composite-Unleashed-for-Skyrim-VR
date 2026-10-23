// Build-time compiler: source changes regenerate the embedded shader.
#define NOMINMAX
#include <Windows.h>
#include <fstream>
#include <iostream>
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeHands.h"
int main(int argc,char** argv){
    if(argc!=2)return 2;
    Microsoft::WRL::ComPtr<ID3DBlob> code,error;
    const auto hr=D3DCompile(afw_native_hands::ExtractShader,sizeof(afw_native_hands::ExtractShader)-1,
        nullptr,nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_IEEE_STRICTNESS,0,&code,&error);
    if(FAILED(hr)){if(error)std::cerr<<static_cast<const char*>(error->GetBufferPointer());return 3;}
    std::ofstream out(argv[1]);if(!out)return 4;
    out<<"#pragma once\n#include <cstdint>\nnamespace afw_depth_hands_bytecode {\ninline constexpr uint8_t Code[]={\n";
    for(size_t i=0;i<code->GetBufferSize();++i){out<<unsigned(static_cast<const uint8_t*>(code->GetBufferPointer())[i])<<',';if(i%32==31)out<<'\n';}
    out<<"};\n}\n";return out?0:5;
}
