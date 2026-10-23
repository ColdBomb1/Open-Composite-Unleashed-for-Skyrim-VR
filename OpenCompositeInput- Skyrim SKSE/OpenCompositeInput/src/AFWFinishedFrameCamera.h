#pragma once
#include "AFWCompactSceneInputs.h"
#include "../../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeFrame.h"

namespace afw_compact_trial {
// Read the renderer's actual two-eye camera block from its CPU upload. This
// does not infer camera motion from headset poses or read GPU constants back.
class FinishedFrameCamera {
public:
    struct Layout {UINT slot=0,size=0;std::array<UINT,6> offsets{};std::array<bool,6> rowMajor{};};
    static bool Reflect(const Bytes& code,Layout& result){
        Ptr<ID3D11ShaderReflection> reflection;
        if(!afw_compact_shader::Reflection(code,afw_compact_shader::Stage::Vertex,reflection))return false;
        D3D11_SHADER_DESC sd{};reflection->GetDesc(&sd);
        const char* names[]{"CameraView","CameraViewProj","CameraPreviousViewProjUnjittered","CameraPosAdjust","CameraPreviousPosAdjust","CameraProj"};
        for(UINT b=0;b<sd.BoundResources;++b){D3D11_SHADER_INPUT_BIND_DESC binding{};reflection->GetResourceBindingDesc(b,&binding);
            if(binding.Type!=D3D_SIT_CBUFFER||binding.BindCount!=1||binding.BindPoint>=14)continue;
            auto buffer=reflection->GetConstantBufferByName(binding.Name);D3D11_SHADER_BUFFER_DESC desc{};buffer->GetDesc(&desc);
            Layout found;found.slot=binding.BindPoint;found.size=desc.Size;unsigned mask=0;
            for(UINT v=0;v<desc.Variables;++v){auto var=buffer->GetVariableByIndex(v);D3D11_SHADER_VARIABLE_DESC d{};var->GetDesc(&d);
                std::string name=d.Name;auto colon=name.rfind("::");if(colon!=std::string::npos)name=name.substr(colon+2);
                for(UINT i=0;i<6;++i)if(name==names[i]){
                    D3D11_SHADER_TYPE_DESC t{};var->GetType()->GetDesc(&t);
                    const bool matrix=i<3||i==5;
                    if(t.Type!=D3D_SVT_FLOAT||t.Elements!=2||
                        (matrix?(t.Rows!=4||t.Columns!=4||(t.Class!=D3D_SVC_MATRIX_ROWS&&t.Class!=D3D_SVC_MATRIX_COLUMNS)):
                            (t.Class!=D3D_SVC_VECTOR||t.Columns!=4))||d.Size!=(matrix?128u:32u)||d.StartOffset+d.Size>desc.Size)return false;
                    found.offsets[i]=d.StartOffset;if(matrix)found.rowMajor[i]=t.Class==D3D_SVC_MATRIX_ROWS;mask|=1u<<i;
                }
            }
            if(mask==63){result=found;return true;}
        }return false;
    }
    static bool Decode(const Layout& layout,std::span<const uint8_t> bytes,uint32_t frame,uint64_t epoch,
        int64_t time,UINT width,UINT height,UINT previousEye,float minDepth,float maxDepth,
        std::array<afw_finished_world::Camera,2>& output){
        if(bytes.size()<layout.size||!epoch||time<=0||width<2||height<2||
            !std::isfinite(minDepth)||!std::isfinite(maxDepth)||minDepth<0||maxDepth>1||minDepth>=maxDepth)return false;
        for(UINT i=0;i<6;++i)if(uint64_t(layout.offsets[i])+((i<3||i==5)?128u:32u)>bytes.size())return false;
        std::array<afw_finished_world::Camera,2> cameras;
        auto matrix=[&](UINT field,UINT eye,std::array<float,16>& to){
            std::array<float,16> from{};memcpy(from.data(),bytes.data()+layout.offsets[field]+eye*64,64);
            for(UINT y=0;y<4;++y)for(UINT x=0;x<4;++x)to[x*4+y]=layout.rowMajor[field]?from[y*4+x]:from[x*4+y];
        };
        for(UINT eye=0;eye<2;++eye){auto& c=cameras[eye];const UINT prior=previousEye<2?previousEye:eye;
            matrix(0,eye,c.view);matrix(1,eye,c.vp);matrix(2,prior,c.previousVP);
            // D3D viewport depth range is part of the stored depth convention.
            for(auto* m:{&c.vp,&c.previousVP})for(UINT col=0;col<4;++col)
                (*m)[col*4+2]=(*m)[col*4+2]*(maxDepth-minDepth)+(*m)[col*4+3]*minDepth;
            memcpy(c.origin.data(),bytes.data()+layout.offsets[3]+eye*16,12);
            memcpy(c.previousOrigin.data(),bytes.data()+layout.offsets[4]+prior*16,12);
            c.eye=eye;c.sequence=frame;c.generation=c.sceneEpoch=epoch;c.displayTime=time;
            c.sourceWidth=width;c.sourceHeight=height;c.crop={0,0,width,height};
            using namespace afw_finished_world::frame_detail;
            // Use the uploaded projection directly. Recovering it through
            // VP*inverse(view) introduces pose-dependent float noise into FOV
            // identity, incorrectly invalidating otherwise unchanged history.
            std::array<float,16> uploadedProjection;matrix(5,eye,uploadedProjection);auto projection=Column(uploadedProjection);
            if(!projection[0]||!projection[5])return false;
            c.renderFov={float((-1-projection[2])/projection[0]),float((1-projection[2])/projection[0]),
                float((1-projection[6])/projection[5]),float((-1-projection[6])/projection[5])};c.displayFov=c.renderFov;
            float n=0,f=0,a=0;if(!Valid(c,n,f,a))return false;
        }output=cameras;return true;
    }
private:
    bool ready_=false;std::array<afw_finished_world::Camera,2> cameras_;std::array<float,2> depthRange_{0,1};
    std::map<Digest,Layout> layouts_;std::string failure_="not_observed";
public:
    void Reset(){ready_=false;failure_="not_observed";}
    bool Ready()const{return ready_;}
    const auto& Cameras()const{return cameras_;}
    const auto& DepthRange()const{return depthRange_;}
    bool Load(const Layout& layout,std::span<const uint8_t> bytes,uint32_t frame,uint64_t epoch,int64_t time,
        UINT width,UINT height,UINT previousEye,float minDepth,float maxDepth){
        ready_=Decode(layout,bytes,frame,epoch,time,width,height,previousEye,minDepth,maxDepth,cameras_);
        if(ready_)depthRange_={minDepth,maxDepth};
        failure_=ready_?"":"camera_layout";return ready_;
    }
    bool Observe(ID3D11DeviceContext* c,const Bytes& code,const UploadReader& reader,uint32_t frame,uint64_t epoch,
        int64_t time,UINT width,UINT height,UINT previousEye){
        if(ready_)return true;
        Digest hash{};if(!afw_compact_shader::Hash(code,hash))return false;
        auto it=layouts_.find(hash);if(it==layouts_.end()){Layout layout;if(!Reflect(code,layout))return false;it=layouts_.emplace(hash,layout).first;}
        Ptr<ID3D11Buffer> buffer;UINT first=0,count=4096;Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
        if(c1)c1->VSGetConstantBuffers1(it->second.slot,1,&buffer,&first,&count);else c->VSGetConstantBuffers(it->second.slot,1,&buffer);
        const auto* bytes=buffer?reader(buffer.Get()):nullptr;
        if(!bytes||uint64_t(first)*16+it->second.size>bytes->size()||uint64_t(count)*16<it->second.size){failure_="camera_upload";return false;}
        UINT n=0;c->RSGetViewports(&n,nullptr);if(n!=1){failure_="camera_viewport";return false;}
        D3D11_VIEWPORT viewport{};c->RSGetViewports(&n,&viewport);
        return Load(it->second,std::span(*bytes).subspan(size_t(first)*16,it->second.size),frame,epoch,time,width,height,
            previousEye,viewport.MinDepth,viewport.MaxDepth);
    }
    JSON Report()const{
        JSON eyes=JSON::array();if(ready_)for(const auto& c:cameras_)eyes.push_back({{"eye",c.eye},{"view",c.view},{"vp",c.vp},
            {"previousVP",c.previousVP},{"origin",c.origin},{"previousOrigin",c.previousOrigin},{"renderFov",c.renderFov}});
        return {{"ready",ready_},{"failure",failure_},{"source","reflected CPU camera upload"},{"gpuReadback",false},{"viewportDepthRange",depthRange_},{"cameras",eyes}};
    }
};
}
