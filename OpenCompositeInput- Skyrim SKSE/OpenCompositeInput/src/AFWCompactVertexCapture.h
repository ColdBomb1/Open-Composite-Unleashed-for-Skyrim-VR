#pragma once
#include "AFWCompactSceneInputs.h"
#include <bit>

namespace afw_compact_trial {
// Diagnostic only: record actual indexed scene vertex results before clipping
// or rasterization. No synthetic geometry, application shader recompilation or app outputs.
// Keeping the packed clip coordinates permits independent offline raster replay.
class VertexCapture {
    struct Output {
        std::string semantic;
        UINT index=0,words=0,offset=0,type=0,system=0,first=0;
    };
    struct Restore {
        ID3D11DeviceContext* c;
        Ptr<ID3D11PixelShader> pixel;
        explicit Restore(ID3D11DeviceContext* context):c(context){c->PSGetShader(&pixel,nullptr,nullptr);}
        ~Restore(){c->SOSetTargets(0,nullptr,nullptr);c->GSSetShader(nullptr,nullptr,0);c->PSSetShader(pixel.Get(),nullptr,0);}
    };
    static bool Save(const std::filesystem::path& path,std::span<const uint8_t> bytes,JSON& result){
        Digest hash{};if(!afw_compact_shader::Hash(bytes,hash))return false;
        std::ofstream f(afw_compact_shader::LongPath(path),std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        if(!f)return false;
        result={{"path",path.string()},{"sha256",afw_compact_shader::Hex(hash)},{"bytes",bytes.size()}};return true;
    }
    static Ptr<ID3D11GeometryShader> StreamShader(ID3D11Device* device,const std::vector<Output>& outputs,UINT stride){
        // The runtime's automatic VS-to-SO shader aliases packed clip/cull
        // distances. Use an explicit bit-preserving copy to ordinary SO
        // semantics. This compiles a diagnostic GS, never the application's VS.
        std::string source="struct Input {";
        for(UINT i=0;i<outputs.size();++i){const auto& o=outputs[i];
            const char* type=o.type==D3D_REGISTER_COMPONENT_FLOAT32?"float":
                o.type==D3D_REGISTER_COMPONENT_UINT32?"uint":o.type==D3D_REGISTER_COMPONENT_SINT32?"int":nullptr;
            if(!type)return {};
            source+=std::string(type)+std::to_string(o.words)+" v"+std::to_string(i)+":"+o.semantic+std::to_string(o.index)+";";
        }
        source+="};struct Output {";
        std::vector<D3D11_SO_DECLARATION_ENTRY> declarations;
        for(UINT i=0;i<outputs.size();++i){const auto& o=outputs[i];
            const char* type=o.type==D3D_REGISTER_COMPONENT_FLOAT32?"float":o.type==D3D_REGISTER_COMPONENT_UINT32?"uint":"int";
            const bool position=o.system==D3D_NAME_POSITION;
            source+=std::string(type)+std::to_string(o.words)+" v"+std::to_string(i)+":"+(position?"SV_Position":"CAPTURE")+std::to_string(position?0:i)+";";
            declarations.push_back({0,position?"SV_Position":"CAPTURE",position?0:i,0,BYTE(o.words),0});
        }
        source+="};[maxvertexcount(3)] void main(triangle Input v[3],inout TriangleStream<Output> stream){"
            "[unroll] for(uint k=0;k<3;++k){Output o;";
        for(UINT i=0;i<outputs.size();++i)source+="o.v"+std::to_string(i)+"=v[k].v"+std::to_string(i)+";";
        source+="stream.Append(o);}stream.RestartStrip();}";
        Ptr<ID3DBlob> code,errors;
        if(FAILED(D3DCompile(source.data(),source.size(),"AFWVertexCapture",nullptr,nullptr,"main","gs_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors)))return {};
        Ptr<ID3D11GeometryShader> shader;
        if(FAILED(device->CreateGeometryShaderWithStreamOutput(code->GetBufferPointer(),code->GetBufferSize(),
            declarations.data(),UINT(declarations.size()),&stride,1,D3D11_SO_NO_RASTERIZED_STREAM,nullptr,&shader)))return {};
        return shader;
    }
public:
    static JSON Run(ID3D11DeviceContext* c,const Program& program,const JSON& command,
                    uint64_t generation,const std::filesystem::path& folder){
        auto reject=[](const char* reason){return JSON{{"available",false},{"reason",reason}};};
        if(!c||!generation||!program.nativeRasterCoordinates||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return reject("context_or_vertex_domain");
        if(afw_native_mirror::QueryGuard::Inspect(c).Blocked())return reject("active_query");
        auto effects=afw_native_mirror::QueryDrawEffects::Inspect(c);
        if(effects.uav||effects.streamOutput)return reject("side_effects");
        const UINT kind=command.value("kind",0u),count=command.value("count",0u),instances=command.value("instances",0u);
        if((kind!=2&&kind!=3)||!count||count%3||instances<2||instances%2||command.value("firstInstance",0u)!=0||!command.contains("start"))return reject("triangle_pair_command");
        const UINT start=command.at("start");const INT base=command.value("base",0);
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
        if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)return reject("triangle_topology");
        Ptr<ID3D11Predicate> predicate;BOOL pv=FALSE;c->GetPredication(&predicate,&pv);if(predicate)return reject("predication");
        UINT classes=0;Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;Ptr<ID3D11PixelShader> ps;
        c->GSGetShader(&gs,nullptr,&classes);if(gs||classes)return reject("geometry_stage");
        c->HSGetShader(&hs,nullptr,&classes);if(hs||classes)return reject("hull_stage");
        c->DSGetShader(&ds,nullptr,&classes);if(ds||classes)return reject("domain_stage");
        c->PSGetShader(&ps,nullptr,&classes);if(classes)return reject("pixel_classes");
        Ptr<ID3D11VertexShader> native;c->VSGetShader(&native,nullptr,&classes);
        if(classes||!native||!afw_compact_shader::NoteCreation(native.Get(),afw_compact_shader::Stage::Vertex,program.original))return reject("vertex_identity");
        Ptr<ID3D11Device> device;c->GetDevice(&device);
        // These selected vertex programs do not consume shared image dimensions.
        // A new program requiring that upload must add its real domain lease.
        afw_compact_shared::Dimensions dimensions;
        if(!dimensions.Prepare(device.Get(),afw_compact_shader::Stage::Vertex,program.original,0)||dimensions.Required())return reject("vertex_dimensions_required");
        Ptr<ID3D11ShaderReflection> reflection;
        if(!afw_compact_shader::Reflection(program.original,afw_compact_shader::Stage::Vertex,reflection))return reject("vertex_reflection");
        D3D11_SHADER_DESC sd{};if(FAILED(reflection->GetDesc(&sd)))return reject("vertex_description");
        std::vector<Output> outputs;UINT words=0;
        for(UINT i=0;i<sd.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};
            if(FAILED(reflection->GetOutputParameterDesc(i,&p)))return reject("output_signature");
            UINT first=0;while(first<4&&!(p.Mask&(1u<<first)))++first;
            const UINT n=std::popcount(unsigned(p.Mask));
            if(!n||(p.Mask>>first)!=((1u<<n)-1))return reject("output_components");
            outputs.push_back({p.SemanticName,p.SemanticIndex,n,words,UINT(p.ComponentType),UINT(p.SystemValueType),first});words+=n;
        }
        const uint64_t nativeVertices=uint64_t(count)*instances,nativeBytes=nativeVertices*words*4;
        if(!words||words>128||nativeBytes>16*1024*1024)return reject("vertex_budget");
        const UINT stride=words*4;
        auto stream=StreamShader(device.Get(),outputs,stride);if(!stream)return reject("stream_shader");
        Ptr<ID3D11InputLayout> layout;c->IAGetInputLayout(&layout);if(!layout)return reject("input_layout");
        std::array<afw_input_layout::Element,32> metadata{};UINT size=sizeof(metadata);
        if(FAILED(layout->GetPrivateData(afw_input_layout::Layout,&size,metadata.data()))||!size||size>sizeof(metadata)||size%sizeof(metadata[0]))return reject("layout_metadata");
        std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
        for(UINT i=0;i<size/sizeof(metadata[0]);++i){const auto& e=metadata[i];if(!memchr(e.semantic,0,sizeof(e.semantic)))return reject("layout_semantic");
            elements.push_back({e.semantic,e.index,DXGI_FORMAT(e.format),e.slot,e.offset,D3D11_INPUT_CLASSIFICATION(e.classification),e.step});}
        afw_compact_shader::Bank bank(device.Get());afw_compact_scene::DrawLease lease;
        if(!lease.Prepare(bank,device.Get(),native.Get(),layout.Get(),elements,program.original,program.cameras[0],program.cameras[1],generation))return reject("vertex_lease_prepare");
        const auto key=program.cameras[0].key;if(!bank.BeginEpoch(generation,std::span(&key,1)))return reject("vertex_epoch");
        Restore restore(c);std::array<Bytes,3> data;
        for(UINT i=0;i<3;++i){
            const UINT vertices=UINT(nativeVertices/(i?2:1)),bytes=vertices*stride;
            D3D11_BUFFER_DESC bd{};bd.ByteWidth=bytes;bd.BindFlags=D3D11_BIND_STREAM_OUTPUT;
            Ptr<ID3D11Buffer> output,staging;
            if(FAILED(device->CreateBuffer(&bd,nullptr,&output)))return reject("stream_buffer");
            bd.BindFlags=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(device->CreateBuffer(&bd,nullptr,&staging)))return reject("stream_staging");
            D3D11_QUERY_DESC qd{D3D11_QUERY_SO_STATISTICS};Ptr<ID3D11Query> query;
            if(FAILED(device->CreateQuery(&qd,&query)))return reject("stream_query");
            UINT emittedInstances=instances;
            if(i){
                const UINT eye=i-1;if(!bank.BeginFrame(generation,eye,eye))return reject("vertex_frame");
                const afw_compact_work::Extent domain{1,1,0,afw_compact_work::Storage::CompactScene,generation};
                const auto plan=lease.Begin(c,bank,domain,eye,{instances,0},true);
                if(!plan.valid)return reject("vertex_lease");emittedInstances=plan.compact.instances;
            }
            auto raw=output.Get();UINT offset=0;c->PSSetShader(nullptr,nullptr,0);c->GSSetShader(stream.Get(),nullptr,0);c->SOSetTargets(1,&raw,&offset);
            c->Begin(query.Get());
            if(kind==2)c->DrawIndexedInstanced(count,emittedInstances,start,base,0);
            else c->DrawInstanced(count,emittedInstances,start,0);
            c->End(query.Get());c->SOSetTargets(0,nullptr,nullptr);c->GSSetShader(nullptr,nullptr,0);
            if(i){lease.End();if(!bank.EndFrame())return reject("vertex_frame_end");}
            c->CopyResource(staging.Get(),output.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
            if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)))return reject("stream_readback");
            data[i].resize(bytes);memcpy(data[i].data(),mapped.pData,bytes);c->Unmap(staging.Get(),0);
            D3D11_QUERY_DATA_SO_STATISTICS stats{};
            if(c->GetData(query.Get(),&stats,sizeof(stats),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK||
                stats.NumPrimitivesWritten!=vertices/3||stats.PrimitivesStorageNeeded!=vertices/3)return reject("incomplete_vertex_stream");
        }
        std::filesystem::create_directories(folder);JSON files=JSON::array(),schema=JSON::array(),differences=JSON::array();
        const std::array<const char*,3> labels{"native","left","right"};
        for(UINT i=0;i<3;++i){JSON file;if(!Save(folder/(std::string(labels[i])+".bin"),data[i],file))return reject("stream_save");
            file["label"]=labels[i];file["vertices"]=nativeVertices/(i?2:1);files.push_back(std::move(file));}
        for(const auto& o:outputs){schema.push_back({{"semantic",o.semantic},{"index",o.index},{"words",o.words},{"wordOffset",o.offset},{"componentType",o.type},{"systemValue",o.system},{"registerStartComponent",o.first}});
            for(UINT eye=0;eye<2;++eye){uint64_t changed=0,nonfinite=0;double maxError=0;
                for(UINT object=0;object<instances/2;++object)for(UINT v=0;v<count;++v)for(UINT k=0;k<o.words;++k){
                    const size_t a=((size_t(object)*count+v)*words+o.offset+k)*4;
                    const size_t b=((size_t(object*2+eye)*count+v)*words+o.offset+k)*4;
                    uint32_t x,y;memcpy(&x,data[0].data()+b,4);memcpy(&y,data[eye+1].data()+a,4);changed+=x!=y;
                    if(o.type==D3D_REGISTER_COMPONENT_FLOAT32){const float f=std::bit_cast<float>(x),g=std::bit_cast<float>(y);
                        if(!std::isfinite(f)||!std::isfinite(g))++nonfinite;else maxError=(std::max)(maxError,std::abs(double(f)-g));}
                }
                differences.push_back({{"semantic",o.semantic},{"index",o.index},{"eye",eye},{"changedComponents",changed},{"nonfiniteComponents",nonfinite},{"maxAbsoluteError",maxError}});
            }
        }
        return {{"available",true},{"actualSceneVertices",true},{"rasterizationDisabled",true},{"nativeShaderRecompiled",false},{"diagnosticCopyShaderCompiled",true},
            {"recordStride",stride},{"verticesPerInstance",count},{"nativeInstances",instances},{"topology",UINT(topology)},
            {"outputs",schema},{"files",files},{"differences",differences},{"nativeProgram",afw_compact_shader::Hex(key.nativeCode)},
            {"wholePipelineReady",false},{"performanceMeasured",false}};
    }
};
}
