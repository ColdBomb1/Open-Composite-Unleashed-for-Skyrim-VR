#pragma once
void TestUIProducer(ID3D11Device* dev,ID3D11DeviceContext* c,const std::filesystem::path& root){
    c->ClearState();constexpr UINT W=128,H=64;
    D3D11_TEXTURE2D_DESC td{};td.Width=W;td.Height=H;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> world,ui,raw,depth;ComPtr<ID3D11RenderTargetView> wr,ur;ComPtr<ID3D11ShaderResourceView> us,rs;
    HR(dev->CreateTexture2D(&td,nullptr,&world));HR(dev->CreateTexture2D(&td,nullptr,&ui));
    HR(dev->CreateRenderTargetView(world.Get(),nullptr,&wr));HR(dev->CreateRenderTargetView(ui.Get(),nullptr,&ur));HR(dev->CreateShaderResourceView(ui.Get(),nullptr,&us));
    td.Width=16;td.Height=8;std::vector<unsigned char> rawPixels(16*8*4,70);D3D11_SUBRESOURCE_DATA pixels{rawPixels.data(),64,0};
    HR(dev->CreateTexture2D(&td,&pixels,&raw));HR(dev->CreateShaderResourceView(raw.Get(),nullptr,&rs));
    td.Width=W;td.Height=H;td.Format=DXGI_FORMAT_R32_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    HR(dev->CreateTexture2D(&td,nullptr,&depth));ComPtr<ID3D11DepthStencilView> dz;D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
    dd.Format=DXGI_FORMAT_D32_FLOAT;dd.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;HR(dev->CreateDepthStencilView(depth.Get(),&dd,&dz));
    // AFW is disabled for native references. Bootstrap from Submit instead of
    // production technique readiness, while keeping the original-hook barrier.
    afw_probe::CaptureRendererWitness witness;
    afw_source_inputs::SubmitV1 submit;submit.context=c;submit.mainDepth=depth.Get();submit.sequence=40;
    Check(witness.Observe(submit)==S_FALSE,"loading established capture owner");
    Check(!witness.Matches(c,41,reinterpret_cast<uint64_t>(depth.Get())),"loading witness accepted");
    submit.worldReady=1;HR(witness.Observe(submit));
    Check(witness.Matches(c,41,reinterpret_cast<uint64_t>(depth.Get())),"native Submit did not bootstrap observer");
    Check(!witness.Matches(c,40,reinterpret_cast<uint64_t>(depth.Get()))&&!witness.Matches(c,42,reinterpret_cast<uint64_t>(depth.Get())),"stale/future renderer accepted");
    Check(!witness.Matches(c,41,reinterpret_cast<uint64_t>(world.Get())),"changed depth accepted");
    Check(!witness.Matches(reinterpret_cast<ID3D11DeviceContext*>(uintptr_t(1)),41,reinterpret_cast<uint64_t>(depth.Get())),"foreign context accepted");
    const std::array<uintptr_t,6> originals{1,2,3,4,5,6};
    Check(!afw_probe::MenuBoundaryCapture::CanAttach(false,originals,GetCurrentThreadId(),GetCurrentThreadId(),true,true),"capture claimed uninstalled draw hooks");
    bool workerAccepted=true;std::thread worker([&]{workerAccepted=witness.Matches(c,41,reinterpret_cast<uint64_t>(depth.Get()));});worker.join();
    Check(!workerAccepted,"worker claimed native capture owner");
    submit.worldReady=0;Check(witness.Observe(submit)==S_FALSE&&!witness.Matches(c,41,reinterpret_cast<uint64_t>(depth.Get())),"loading failed to revoke witness");
    submit.worldReady=1;submit.sequence=100;HR(witness.Observe(submit));
    Check(witness.Matches(c,101,reinterpret_cast<uint64_t>(depth.Get())),"save reload failed to requalify");
    // Live V98 R2: the same context submitted loading frames 802-804 on one
    // thread and gameplay frame 805 on another. Ownership must migrate only
    // through a newer validated Submit, never from a SetupGeometry worker.
    bool migrated=false,oldSubmitRejected=false;
    std::thread gameplay([&]{
        auto next=submit;next.sequence=101;
        migrated=witness.Observe(next)==S_OK && witness.Matches(c,102,reinterpret_cast<uint64_t>(depth.Get()));
        next.sequence=100;
        oldSubmitRejected=witness.Observe(next)==E_INVALIDARG && witness.Matches(c,102,reinterpret_cast<uint64_t>(depth.Get()));
    });gameplay.join();
    Check(migrated && oldSubmitRejected,"newer Submit thread handoff failed");
    Check(!witness.Matches(c,102,reinterpret_cast<uint64_t>(depth.Get())),"old renderer retained grant");
    submit.sequence=101;Check(witness.Observe(submit)==RPC_E_WRONG_THREAD,"same-frame worker stole grant");
    submit.sequence=102;HR(witness.Observe(submit));
    Check(witness.Matches(c,103,reinterpret_cast<uint64_t>(depth.Get())),"later renderer could not recover after handoff");
    submit.sequence=UINT32_MAX;afw_probe::CaptureRendererWitness wrap;HR(wrap.Observe(submit));
    Check(wrap.Matches(c,0,reinterpret_cast<uint64_t>(depth.Get())),"sequence wrap rejected");
    submit.sequence=0;HR(wrap.Observe(submit));Check(wrap.Matches(c,1,reinterpret_cast<uint64_t>(depth.Get())),"post-wrap submit rejected");
    submit.version=9;Check(witness.Observe(submit)==E_INVALIDARG,"unknown witness ABI accepted");
    ComPtr<ID3DBlob> vc,pc,error;ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    const char* vt="float4 main(float4 p:POSITION):SV_Position{return p;}";
    const char* pt="Texture2D<float4>T:register(t0);float4 main(float4 p:SV_Position):SV_Target{return T.Load(int3(0,0,0));}";
    HR(D3DCompile(vt,strlen(vt),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&vc,&error));HR(dev->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs));
    HR(D3DCompile(pt,strlen(pt),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&pc,&error));HR(dev->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps));
    Check(afw_ui_capture::Store(vs.Get(),afw_ui_capture::Bytecode,vc->GetBufferPointer(),UINT(vc->GetBufferSize())),"VS private data");
    Check(afw_ui_capture::Store(ps.Get(),afw_ui_capture::Bytecode,pc->GetBufferPointer(),UINT(pc->GetBufferSize())),"PS private data");
    D3D11_INPUT_ELEMENT_DESC e{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,3,0,D3D11_INPUT_PER_VERTEX_DATA,0};ComPtr<ID3D11InputLayout> layout;
    Check(afw_ui_capture::LayoutHooks::Attach(dev)&&afw_ui_capture::LayoutHooks::Attach(dev),"real layout creation hook attach/reuse");
    HR(dev->CreateInputLayout(&e,1,vc->GetBufferPointer(),vc->GetBufferSize(),&layout));
    UINT capturedLayoutSize=0;HR(layout->GetPrivateData(afw_ui_capture::Layout,&capturedLayoutSize,nullptr));
    Check(capturedLayoutSize==sizeof(afw_ui_capture::Element),"real public CreateInputLayout was not captured");
    const auto shaderBytes=afw_ui_capture::stored.load(),layoutBytes=afw_ui_capture::layoutStored.load();
    Check(afw_ui_capture::Store(vs.Get(),afw_ui_capture::Bytecode,vc->GetBufferPointer(),UINT(vc->GetBufferSize()))&&
        afw_ui_capture::DescribeLayout(layout.Get(),&e,1),"interned metadata rejected");
    Check(afw_ui_capture::stored.load()==shaderBytes&&afw_ui_capture::layoutStored.load()==layoutBytes,"interned metadata charged twice");
    auto otherElement=e;otherElement.InputSlot=4;ComPtr<ID3D11InputLayout> lateLayout;
    afw_ui_capture::stored=128ull*1024*1024; // exhausted shader-permutation quota
    HR(dev->CreateInputLayout(&otherElement,1,vc->GetBufferPointer(),vc->GetBufferSize(),&lateLayout));
    capturedLayoutSize=0;const bool reserved=SUCCEEDED(lateLayout->GetPrivateData(afw_ui_capture::Layout,&capturedLayoutSize,nullptr));
    afw_ui_capture::stored=shaderBytes;
    Check(reserved&&afw_ui_capture::layoutStored.load()==layoutBytes+sizeof(afw_ui_capture::Element),"shader permutations starved layout reserve");
    std::vector<unsigned char> vbBytes(70016);const float vertices[]={-1,-1,0,1,-1,3,0,1,3,-1,0,1};memcpy(vbBytes.data()+16,vertices,sizeof(vertices));
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=UINT(vbBytes.size());bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;D3D11_SUBRESOURCE_DATA vd{vbBytes.data(),0,0};ComPtr<ID3D11Buffer> vb;
    HR(dev->CreateBuffer(&bd,&vd,&vb));const UINT stride=16,offset=16;c->IASetVertexBuffers(3,1,vb.GetAddressOf(),&stride,&offset);
    const UINT indices[]={0,0,1,2};bd.ByteWidth=sizeof(indices);bd.BindFlags=D3D11_BIND_INDEX_BUFFER;vd.pSysMem=indices;ComPtr<ID3D11Buffer> ib;
    HR(dev->CreateBuffer(&bd,&vd,&ib));c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R32_UINT,4);
    const float constants[]={1,2,3,4};bd.ByteWidth=16;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;vd.pSysMem=constants;ComPtr<ID3D11Buffer> cb;
    HR(dev->CreateBuffer(&bd,&vd,&cb));c->VSSetConstantBuffers(2,1,cb.GetAddressOf());
    c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;ComPtr<ID3D11RasterizerState> raster;
    HR(dev->CreateRasterizerState(&rd,&raster));c->RSSetState(raster.Get());D3D11_VIEWPORT vp{0,0,float(W),float(H),0,1};c->RSSetViewports(1,&vp);
    D3D11_DEPTH_STENCIL_DESC sd{};sd.DepthFunc=D3D11_COMPARISON_ALWAYS;ComPtr<ID3D11DepthStencilState> noDepth;HR(dev->CreateDepthStencilState(&sd,&noDepth));c->OMSetDepthStencilState(noDepth.Get(),0);
    D3D11_BLEND_DESC bl{};auto& b=bl.RenderTarget[0];b.BlendEnable=TRUE;b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_SRC_ALPHA;
    b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=15;ComPtr<ID3D11BlendState> blend;HR(dev->CreateBlendState(&bl,&blend));
    const auto finalBindings=[&]{c->OMSetRenderTargets(1,wr.GetAddressOf(),nullptr);c->PSSetShaderResources(0,1,us.GetAddressOf());c->OMSetBlendState(blend.Get(),nullptr,~0u);};
    afw_probe::MenuBoundaryCapture capture;capture.Arm(root,true);auto now=std::chrono::steady_clock::now();uint32_t seq=1;
    Check(!capture.NeedsComputeObserver(),"raster producer depends on compute hooks");
    Check(afw_probe::MenuBoundaryCapture::HooksReady(true,true,capture.NeedsComputeObserver(),false),"unrelated compute failure blocks raster capture");
    Check(!afw_probe::MenuBoundaryCapture::HooksReady(false,true,false,true)&&!afw_probe::MenuBoundaryCapture::HooksReady(true,false,false,true),"missing raster hooks accepted");
    const auto tick=[&](bool menu){capture.BeginFrame(c,seq++,0,depth.Get(),true,menu,false,0,now);};
    const auto qualify=[&]{finalBindings();capture.FinalUI(c,seq-1,reinterpret_cast<uint64_t>(depth.Get()),true);};
    tick(false);qualify();tick(true);qualify();now+=std::chrono::seconds(2);tick(true);Check(capture.Selected(),"producer not selected after qualification");
    c->PSSetShaderResources(0,1,rs.GetAddressOf());c->OMSetRenderTargets(1,wr.GetAddressOf(),dz.Get());
    capture.BeforeDraw(c,"DrawIndexed",3,0,0,0,0);capture.AfterDraw(c); // same grid, wrong resource
    const float zero[4]={};c->ClearRenderTargetView(ur.Get(),zero);c->OMSetRenderTargets(1,ur.GetAddressOf(),dz.Get());
    capture.BeforeDraw(c,"DrawIndexed",3,0,0,0,0);Check(capture.Failure().empty(),capture.Failure().c_str());
    c->DrawIndexed(3,0,0);capture.AfterDraw(c);
    std::vector<unsigned char> changed(vbBytes.size(),0);c->UpdateSubresource(vb.Get(),0,nullptr,changed.data(),0,0);
    const float changedCB[4]={};c->UpdateSubresource(cb.Get(),0,nullptr,changedCB,0,0);
    const float bg[4]={.2f,.3f,.4f,1};c->ClearRenderTargetView(wr.Get(),bg);finalBindings();
    capture.FinalUI(c,seq-1,reinterpret_cast<uint64_t>(depth.Get()),true);
    c->UpdateSubresource(vb.Get(),0,nullptr,vbBytes.data(),0,0);c->DrawIndexed(3,0,0);
    capture.FinalUI(c,seq-1,reinterpret_cast<uint64_t>(depth.Get()),false);c->Flush();
    for(unsigned i=0;i<1000&&!capture.Completed()&&capture.Failure().empty();++i){tick(false);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    Check(capture.Failure().empty(),capture.Failure().c_str());Check(capture.Completed()==1,"producer fence/readback failed");
    auto meta=Read(root/"sample-1.txt");std::string text(meta.begin(),meta.end());
    Check(text.find("ui_producer_draws=1")!=std::string::npos,"captured unrelated world draw");
    Check(text.find("final-draw1-vb3_binding=16,16")!=std::string::npos,"nonzero slot/offset lost");
    Check(Read(root/"sample-1-final-draw1-vb3.bin")==vbBytes,"geometry not frozen before draw");
    const auto cbSaved=Read(root/"sample-1-final-draw1-vs-b2.bin");Check(cbSaved.size()==sizeof(constants)&&!memcmp(cbSaved.data(),constants,sizeof(constants)),"constants not frozen before draw");
    Check(Read(root/"sample-1-final-draw1-raw-t0.bin")==rawPixels,"raw menu source omitted");
    auto saved=Read(root/"sample-1-final-draw1-vs-bytecode.bin");Check(saved.size()==vc->GetBufferSize()&&!memcmp(saved.data(),vc->GetBufferPointer(),saved.size()),"shader bytecode changed");
    saved=Read(root/"sample-1-final-draw1-layout-elements.bin");Check(saved.size()==sizeof(afw_ui_capture::Element),"layout format changed");
    const auto* el=reinterpret_cast<const afw_ui_capture::Element*>(saved.data());Check(el->slot==3&&std::string(el->semantic)=="POSITION","layout slot/name lost");
    auto before=Read(root/"sample-1-world-before-ui-full.bin"),after=Read(root/"sample-1-world-after-ui-full.bin"),assembled=Read(root/"sample-1-assembled-ui-full.bin");
    Check(before.size()==W*H*4&&after.size()==before.size()&&assembled.size()==before.size(),"full composite planes missing");
    for(size_t i=0;i<after.size();++i){const auto p=i/4*4;const float expected=std::min(255.f,assembled[i]+before[i]*assembled[p+3]/255.f);
        Check(std::abs(after[i]-expected)<=1.1f,"producer capture changed original final composition");}
    std::istringstream lines(text);std::string line;std::set<std::string> names;
    while(std::getline(lines,line))if(line.find("_layout=")!=std::string::npos)Check(names.insert(line.substr(0,line.find('='))).second,"duplicate captured plane");
    afw_probe::MenuBoundaryCapture missing;missing.Arm(root/"missing-shader",true);
    for(uint32_t s=1;s<=3;++s){missing.BeginFrame(c,s,0,depth.Get(),true,true,false,0,now+std::chrono::seconds(s));
        if(s<3){finalBindings();missing.FinalUI(c,s,reinterpret_cast<uint64_t>(depth.Get()),true);}}
    Check(missing.Selected(),"missing-shader test not selected");ComPtr<ID3D11PixelShader> unknown;
    HR(dev->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&unknown));c->PSSetShader(unknown.Get(),nullptr,0);
    c->PSSetShaderResources(0,1,rs.GetAddressOf());c->OMSetRenderTargets(1,ur.GetAddressOf(),dz.Get());
    missing.BeforeDraw(c,"DrawIndexed",3,0,0,0,0);Check(missing.Failure()=="ui_shader_or_layout_not_observed","unknown shader capture certified");
    ComPtr<ID3D11PixelShader> still;c->PSGetShader(&still,nullptr,nullptr);Check(still==unknown,"capture failure changed game shader");
    ComPtr<ID3D11RenderTargetView> stillRT;ComPtr<ID3D11DepthStencilView> stillDepth;c->OMGetRenderTargets(1,&stillRT,&stillDepth);
    Check(stillRT==ur&&stillDepth==dz,"capture failure changed game render targets");
    // Exercise the collector, not just its witness, across the real startup
    // handoff. Incomplete captures fail explicitly; qualification must restart.
    afw_probe::MenuBoundaryCapture handed;handed.Arm(root/"handoff",true);
    afw_source_inputs::SubmitV1 hand;hand.context=c;hand.mainDepth=depth.Get();hand.worldReady=1;hand.sequence=802;
    HR(handed.rendererWitness.Observe(hand));Check(handed.AdoptRenderer(c,803,reinterpret_cast<uint64_t>(depth.Get())),"loading owner not adopted");
    handed.BeginFrame(c,803,0,depth.Get(),true,false,false,0,now);finalBindings();handed.FinalUI(c,803,reinterpret_cast<uint64_t>(depth.Get()),true);
    bool adopted=false,unwitnessed=false,qualifiedReset=false;
    std::thread render([&]{
        unwitnessed=!handed.AdoptRenderer(c,804,reinterpret_cast<uint64_t>(depth.Get()));
        hand.sequence=804;
        if(handed.rendererWitness.Observe(hand)!=S_OK)return;
        adopted=handed.AdoptRenderer(c,805,reinterpret_cast<uint64_t>(depth.Get()));
        handed.BeginFrame(c,805,0,depth.Get(),true,true,false,0,now);
        handed.BeginFrame(c,806,0,depth.Get(),true,true,false,0,now+std::chrono::seconds(3));
        qualifiedReset=!handed.Selected(); // the old owner's UI identity is invalid
        finalBindings();handed.FinalUI(c,806,reinterpret_cast<uint64_t>(depth.Get()),true);
        handed.BeginFrame(c,807,0,depth.Get(),true,true,false,0,now+std::chrono::seconds(4));
        qualifiedReset=qualifiedReset && handed.Selected();
    });render.join();
    Check(adopted&&unwitnessed&&qualifiedReset&&handed.Failure().empty(),"collector thread handoff/qualification failed");
    hand.sequence=807;HR(handed.rendererWitness.Observe(hand));
    Check(!handed.AdoptRenderer(c,808,reinterpret_cast<uint64_t>(depth.Get()))&&handed.Failure()=="menu_renderer_handoff_incomplete","unfinished capture crossed renderer threads");
    c->ClearState();
}
