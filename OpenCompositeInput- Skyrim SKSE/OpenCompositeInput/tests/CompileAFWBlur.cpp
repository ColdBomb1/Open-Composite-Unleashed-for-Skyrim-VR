// Build-time only. The game never invokes a shader compiler for this feature.
#include <Windows.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
using Microsoft::WRL::ComPtr;
int main(int argc,char**argv){
    if(argc!=4)return 2;
    std::ofstream out(argv[3]);if(!out)return 3;
    out<<"#pragma once\n#include <cstdint>\nnamespace afw_blur::bytecode {\n";
    const auto emit=[&](const char* name,const void* data,size_t size){out<<"inline constexpr uint8_t "<<name<<"[]={\n";for(size_t i=0;i<size;++i){out<<unsigned(static_cast<const uint8_t*>(data)[i])<<',';if(i%32==31)out<<'\n';}out<<"};\n";};
    for(int axis=0;axis<2;++axis){
        std::ifstream file(std::filesystem::path(argv[2])/(axis?"native-v.dxbc":"native-h.dxbc"),std::ios::binary);
        std::vector<char> native((std::istreambuf_iterator<char>(file)),{});if(native.empty())return 4;
        emit(axis?"NativeV":"NativeH",native.data(),native.size());
        D3D_SHADER_MACRO defs[]={{"BLUR_HORIZONTAL",axis?"0":"1"},{nullptr,nullptr}};
        ComPtr<ID3DBlob> code,error;const auto path=std::filesystem::path(argv[1]);
        const auto hr=D3DCompileFromFile(path.c_str(),defs,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
        if(FAILED(hr)){if(error)std::cerr<<static_cast<char*>(error->GetBufferPointer());return 5;}
        emit(axis?"TiledV":"TiledH",code->GetBufferPointer(),code->GetBufferSize());
    }
    out<<"}\n";return out?0:6;
}
