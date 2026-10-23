#pragma once
#include "AFWCompactDepthStream.h"
#include "AFWNativeCoordinateMaterials.h"

namespace afw_compact_trial {
// A bounded UI draw snapshot for replay after the finished world warp. Only
// declared shader inputs and IA streams are copied. No native scene image is
// accepted as a sampled input, and later game writes cannot change the snapshot.
class RetainedUIDraw {
    struct Constant {UINT slot=0,first=0,count=4096;Ptr<ID3D11Buffer> buffer;Bytes cpu;};
    struct View {UINT slot=0;Ptr<ID3D11ShaderResourceView> view;};
    struct Sampler {UINT slot=0;Ptr<ID3D11SamplerState> state;};
    struct Stage {std::vector<Constant> constants;std::vector<View> views;std::vector<Sampler> samplers;};
    struct Vertex {UINT slot=0,stride=0,offset=0;Ptr<ID3D11Buffer> buffer;};
    Stage vertexBindings_,pixelBindings_;
    std::vector<Vertex> vertices_;
    Ptr<ID3D11Buffer> indices_;DXGI_FORMAT indexFormat_=DXGI_FORMAT_UNKNOWN;UINT indexOffset_=0;
    Ptr<ID3D11VertexShader> vertex_;Ptr<ID3D11PixelShader> pixel_;Ptr<ID3D11InputLayout> layout_;
    Ptr<ID3D11BlendState> blend_;std::array<float,4> blendFactor_{};UINT sampleMask_=0;
    Ptr<ID3D11DepthStencilState> depth_;UINT stencil_=0;
    Ptr<ID3D11RasterizerState> raster_;
    D3D11_VIEWPORT viewport_{};D3D11_RECT scissor_{};bool clipped_=false;
    Program program_;JSON command_;
    std::unique_ptr<afw_compact_shader::Bank> bank_;
    afw_compact_scene::DrawLease draw_;
    uint64_t generation_=0,bytes_=0;bool ready_=false;UINT sequence_=0;bool replayed_=false;
    Ptr<ID3D11Resource> Copy(ID3D11DeviceContext* c,ID3D11Resource* source,UINT width,UINT height){
        if(!source)throw std::runtime_error("ui_copy_null");
        Ptr<ID3D11Device> d;c->GetDevice(&d);Ptr<ID3D11Resource> result;
        D3D11_RESOURCE_DIMENSION kind;source->GetType(&kind);
        if(kind==D3D11_RESOURCE_DIMENSION_BUFFER){
            Ptr<ID3D11Buffer> b;source->QueryInterface(IID_PPV_ARGS(&b));D3D11_BUFFER_DESC desc{};b->GetDesc(&desc);
            if(desc.ByteWidth>16*1024*1024)throw std::runtime_error("ui_buffer_budget");
            desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=0;Ptr<ID3D11Buffer> copy;
            if(FAILED(d->CreateBuffer(&desc,nullptr,&copy)))throw std::runtime_error("ui_buffer_copy");result=copy;bytes_+=desc.ByteWidth;
        }else if(kind==D3D11_RESOURCE_DIMENSION_TEXTURE2D){
            Ptr<ID3D11Texture2D> t;source->QueryInterface(IID_PPV_ARGS(&t));D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);
            if((desc.Width==width&&desc.Height==height)||desc.SampleDesc.Count!=1||desc.ArraySize!=1||desc.Width>4096||desc.Height>4096)
                throw std::runtime_error("ui_scene_input_or_texture_contract");
            // Eight bytes per texel safely bounds supported UI/SH inputs;
            // compressed inputs consume less. Mip chains fit the factor two.
            bytes_+=uint64_t(desc.Width)*desc.Height*16;
            desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=0;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags=0;
            Ptr<ID3D11Texture2D> copy;if(FAILED(d->CreateTexture2D(&desc,nullptr,&copy)))throw std::runtime_error("ui_texture_copy");result=copy;
        }else throw std::runtime_error("ui_resource_dimension");
        if(bytes_>160ull*1024*1024)throw std::runtime_error("ui_snapshot_budget");
        c->CopyResource(result.Get(),source);return result;
    }
    void CaptureStage(ID3D11DeviceContext* c,const Bytes& code,bool pixel,Stage& stage,const UploadReader& reader,UINT width,UINT height){
        Ptr<ID3D11Device> d;c->GetDevice(&d);Ptr<ID3D11DeviceContext1> c1;c->QueryInterface(IID_PPV_ARGS(&c1));
        Ptr<ID3D11ShaderReflection> reflection;
        if(!afw_compact_shader::Reflection(code,pixel?afw_compact_shader::Stage::Pixel:afw_compact_shader::Stage::Vertex,reflection))throw std::runtime_error("ui_reflection");
        D3D11_SHADER_DESC sd{};reflection->GetDesc(&sd);
        if(pixel)for(UINT i=0;i<sd.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC input{};reflection->GetInputParameterDesc(i,&input);
            if(input.SystemValueType==D3D_NAME_POSITION&&input.ReadWriteMask)throw std::runtime_error("ui_pixel_native_raster_input");}
        for(UINT i=0;i<sd.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};reflection->GetResourceBindingDesc(i,&b);
            for(UINT j=0;j<b.BindCount;++j){const UINT slot=b.BindPoint+j;
                if(b.Type==D3D_SIT_CBUFFER){
                    if(slot>=14)throw std::runtime_error("ui_constant_slot");Constant item;item.slot=slot;Ptr<ID3D11Buffer> original;
                    if(pixel){if(c1)c1->PSGetConstantBuffers1(slot,1,&original,&item.first,&item.count);else c->PSGetConstantBuffers(slot,1,&original);}
                    else {if(c1)c1->VSGetConstantBuffers1(slot,1,&original,&item.first,&item.count);else c->VSGetConstantBuffers(slot,1,&original);}
                    if(original){auto copy=Copy(c,original.Get(),width,height);copy.As(&item.buffer);if(auto cpu=reader(original.Get()))item.cpu=*cpu;}
                    stage.constants.push_back(std::move(item));
                }else if(b.Type==D3D_SIT_SAMPLER){
                    if(slot>=16)throw std::runtime_error("ui_sampler_slot");Sampler item;item.slot=slot;
                    if(pixel)c->PSGetSamplers(slot,1,&item.state);else c->VSGetSamplers(slot,1,&item.state);stage.samplers.push_back(std::move(item));
                }else if(b.Type==D3D_SIT_TEXTURE||b.Type==D3D_SIT_TBUFFER||b.Type==D3D_SIT_STRUCTURED||b.Type==D3D_SIT_BYTEADDRESS){
                    if(slot>=128)throw std::runtime_error("ui_view_slot");View item;item.slot=slot;Ptr<ID3D11ShaderResourceView> original;
                    if(pixel)c->PSGetShaderResources(slot,1,&original);else c->VSGetShaderResources(slot,1,&original);
                    if(original){Ptr<ID3D11Resource> r;original->GetResource(&r);auto copy=Copy(c,r.Get(),width,height);
                        D3D11_SHADER_RESOURCE_VIEW_DESC view{};original->GetDesc(&view);
                        if(FAILED(d->CreateShaderResourceView(copy.Get(),&view,&item.view)))throw std::runtime_error("ui_view_copy");}
                    stage.views.push_back(std::move(item));
                }else throw std::runtime_error("ui_shader_write");
            }
        }
    }
    void BindStage(ID3D11DeviceContext1* c,const Stage& stage,bool pixel)const{
        for(const auto& b:stage.constants){auto* p=b.buffer.Get();
            if(!b.first&&b.count==4096){if(pixel)c->PSSetConstantBuffers(b.slot,1,&p);else c->VSSetConstantBuffers(b.slot,1,&p);}
            else if(pixel)c->PSSetConstantBuffers1(b.slot,1,&p,&b.first,&b.count);else c->VSSetConstantBuffers1(b.slot,1,&p,&b.first,&b.count);}
        for(const auto& b:stage.views){auto* p=b.view.Get();if(pixel)c->PSSetShaderResources(b.slot,1,&p);else c->VSSetShaderResources(b.slot,1,&p);}
        for(const auto& b:stage.samplers){auto* p=b.state.Get();if(pixel)c->PSSetSamplers(b.slot,1,&p);else c->VSSetSamplers(b.slot,1,&p);}
    }
public:
    void Capture(ID3D11DeviceContext* c,const Program& program,const Bytes& pixelCode,const JSON& state,const JSON& command,
        const UploadReader& reader,UINT width,UINT height,uint64_t generation){
        if(ready_||!c||!generation||!program.nativeRasterCoordinates||!NativeCoordinateMaterials::ReadOnlyDepth(c))throw std::runtime_error("ui_capture_contract");
        const UINT kind=command.value("kind",0u),instances=command.value("instances",0u);
        if((kind!=2&&kind!=3)||!instances||(instances&1)||instances>32)throw std::runtime_error("ui_capture_instances");
        if(!NativeRasterPlacement(c,program,reader))throw std::runtime_error("ui_capture_placement");
        UINT classes=0;c->VSGetShader(&vertex_,nullptr,&classes);if(classes)throw std::runtime_error("ui_vertex_classes");
        c->PSGetShader(&pixel_,nullptr,&classes);if(classes||!vertex_||!pixel_)throw std::runtime_error("ui_pixel_classes");
        Ptr<ID3D11GeometryShader> gs;Ptr<ID3D11HullShader> hs;Ptr<ID3D11DomainShader> ds;c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        if(gs||hs||ds||afw_native_mirror::QueryDrawEffects::Inspect(c).streamOutput)throw std::runtime_error("ui_extra_stage");
        c->IAGetInputLayout(&layout_);if(!layout_)throw std::runtime_error("ui_layout");
        c->OMGetBlendState(&blend_,blendFactor_.data(),&sampleMask_);c->OMGetDepthStencilState(&depth_,&stencil_);c->RSGetState(&raster_);
        if(depth_){D3D11_DEPTH_STENCIL_DESC dd{};depth_->GetDesc(&dd);if(dd.StencilEnable)throw std::runtime_error("ui_stencil_requires_ownership");}
        UINT n=1;c->RSGetViewports(&n,&viewport_);if(n!=1||viewport_.TopLeftX||viewport_.TopLeftY||viewport_.Width!=float(width)||viewport_.Height!=float(height))throw std::runtime_error("ui_viewport");
        D3D11_RASTERIZER_DESC rd{};
        if(raster_)raster_->GetDesc(&rd);
        else {rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_BACK;rd.DepthClipEnable=TRUE;}
        clipped_=rd.ScissorEnable;n=1;c->RSGetScissorRects(&n,&scissor_);
        if(clipped_&&n!=1)throw std::runtime_error("ui_scissor");
        // Retain native raster coordinates for interpolation, but allow writes
        // only to the chosen eye. Translating the viewport changes subpixel
        // interpolation rounding on hardware, especially at text edges.
        rd.ScissorEnable=TRUE;Ptr<ID3D11Device> rasterDevice;c->GetDevice(&rasterDevice);raster_.Reset();
        if(FAILED(rasterDevice->CreateRasterizerState(&rd,&raster_)))throw std::runtime_error("ui_eye_scissor_state");
        std::vector<D3D11_INPUT_ELEMENT_DESC> elements;std::set<UINT> slots;
        // The JSON owns semantic strings through DrawLease::Prepare below.
        for(const auto& e:state.at("inputAssembler").at("elements")){
            elements.push_back({e.at("semantic").get_ref<const std::string&>().c_str(),e.at("index"),DXGI_FORMAT(e.at("format").get<UINT>()),e.at("slot"),e.at("offset"),D3D11_INPUT_CLASSIFICATION(e.at("classification").get<UINT>()),e.at("step")});slots.insert(e.at("slot").get<UINT>());}
        for(UINT slot:slots){if(slot>=32)throw std::runtime_error("ui_vertex_slot");Vertex v;v.slot=slot;Ptr<ID3D11Buffer> source;
            c->IAGetVertexBuffers(slot,1,&source,&v.stride,&v.offset);if(!source)throw std::runtime_error("ui_vertex_missing");auto copy=Copy(c,source.Get(),width,height);copy.As(&v.buffer);vertices_.push_back(std::move(v));}
        if(kind==2){Ptr<ID3D11Buffer> source;c->IAGetIndexBuffer(&source,&indexFormat_,&indexOffset_);if(!source)throw std::runtime_error("ui_index_missing");auto copy=Copy(c,source.Get(),width,height);copy.As(&indices_);}
        CaptureStage(c,program.original,false,vertexBindings_,reader,width,height);CaptureStage(c,pixelCode,true,pixelBindings_,reader,width,height);
        Ptr<ID3D11Device> d;c->GetDevice(&d);bank_=std::make_unique<afw_compact_shader::Bank>(d.Get());
        if(!afw_compact_shader::NoteCreation(vertex_.Get(),afw_compact_shader::Stage::Vertex,program.original)||
           !afw_compact_shader::NoteCreation(pixel_.Get(),afw_compact_shader::Stage::Pixel,pixelCode))throw std::runtime_error("ui_shader_identity");
        if(!afw_input_layout::Matches(layout_.Get(),elements))throw std::runtime_error("ui_draw_layout_metadata");
        if(!bank_->Install(vertex_.Get(),program.original,program.cameras[0],program.cameras[1]))throw std::runtime_error("ui_draw_bank_install");
        if(!draw_.Prepare(*bank_,d.Get(),vertex_.Get(),layout_.Get(),elements,program.original,program.cameras[0],program.cameras[1],generation))throw std::runtime_error("ui_draw_prepare");
        if(!bank_->BeginEpoch(generation,std::array{program.cameras[0].key},3))throw std::runtime_error("ui_bank_epoch");
        program_=program;command_=command;generation_=generation;ready_=true;
    }
    void Replay(ID3D11DeviceContext1* c,UINT eye,UINT width,UINT height){
        if(!ready_||eye>1||viewport_.Width!=float(width*2)||viewport_.Height!=float(height))throw std::runtime_error("ui_replay_state");
        c->IASetInputLayout(layout_.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for(const auto& v:vertices_){auto* p=v.buffer.Get();c->IASetVertexBuffers(v.slot,1,&p,&v.stride,&v.offset);}
        if(indices_)c->IASetIndexBuffer(indices_.Get(),indexFormat_,indexOffset_);
        c->VSSetShader(vertex_.Get(),nullptr,0);c->PSSetShader(pixel_.Get(),nullptr,0);BindStage(c,vertexBindings_,false);BindStage(c,pixelBindings_,true);
        c->OMSetBlendState(blend_.Get(),blendFactor_.data(),sampleMask_);c->OMSetDepthStencilState(depth_.Get(),stencil_);c->RSSetState(raster_.Get());
        c->RSSetViewports(1,&viewport_);
        D3D11_RECT scissor{LONG(eye*width),0,LONG((eye+1)*width),LONG(height)};
        if(clipped_){scissor.left=(std::max)(scissor.left,scissor_.left);scissor.top=(std::max)(scissor.top,scissor_.top);
            scissor.right=(std::max)(scissor.left,(std::min)(scissor.right,scissor_.right));scissor.bottom=(std::max)(scissor.top,(std::min)(scissor.bottom,scissor_.bottom));}
        c->RSSetScissorRects(1,&scissor);
        auto reader=[&](ID3D11Buffer* b)->const Bytes*{for(auto* s:{&vertexBindings_,&pixelBindings_})for(auto& cb:s->constants)if(cb.buffer.Get()==b&&!cb.cpu.empty())return &cb.cpu;return nullptr;};
        if(!NativeRasterPlacement(c,program_,reader))throw std::runtime_error("ui_replay_placement");
        // No dimension rewrite is needed by this qualified UI shader. Fail if
        // a future version acquires screen-sized input dependencies.
        afw_compact_shared::Upload upload;if(!SharedUpload(c,false,program_,reader,upload)||upload.buffer)throw std::runtime_error("ui_replay_screen_dimensions");
        sequence_=replayed_?sequence_+1:eye;
        if(!bank_->BeginFrame(generation_,sequence_,eye))throw std::runtime_error("ui_bank_frame");
        auto plan=draw_.Begin(c,*bank_,{width,height,0,afw_compact_work::Storage::CompactScene,generation_},eye,{command_.at("instances"),command_.at("firstInstance")},true);
        if(!plan.valid)throw std::runtime_error("ui_instance_plan");
        if(command_.at("kind")==2)c->DrawIndexedInstanced(command_.at("count"),plan.compact.instances,command_.at("start"),command_.at("base"),plan.compact.firstInstance);
        else c->DrawInstanced(command_.at("count"),plan.compact.instances,command_.at("start"),plan.compact.firstInstance);
        draw_.End();if(!bank_->EndFrame())throw std::runtime_error("ui_bank_end");replayed_=true;
    }
    uint64_t SnapshotBytes()const{return bytes_;}
};
}
