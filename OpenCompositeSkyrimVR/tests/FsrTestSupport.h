#pragma once
#include "DlssTestSupport.h"
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <vector>
struct FsrTestRecorder {
    unsigned debugErrors=0;
    unsigned evaluations=0;
    int index=0;
    bool reset=false,composition=false;
    uint32_t contextFlags=0,dispatchFlags=0;
    ID3D11Texture2D* depth=nullptr;
    void CheckMessages(ID3D12Device* device) {
        if (!device) return;
        ID3D12InfoQueue* info=nullptr;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&info)))) return;
        for (uint64_t i=0;i<info->GetNumStoredMessages();++i) {
            SIZE_T size=0;info->GetMessage(i,nullptr,&size);
            std::vector<uint8_t> bytes(size);
            auto* message=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
            info->GetMessage(i,message,&size);
            if (message->Severity<=D3D12_MESSAGE_SEVERITY_ERROR) {
                ++debugErrors;std::fprintf(stderr,"D3D12: %s\n",message->pDescription);
            }
        }
        info->ClearStoredMessages();info->Release();
    }
    void Record(int i,bool r,uint32_t c,uint32_t d,ID3D11Texture2D* z,bool t) {
        ++evaluations;index=i;reset=r;contextFlags=c;dispatchFlags=d;depth=z;composition=t;
    }
};
inline FsrTestRecorder fsrTestRecorder;
