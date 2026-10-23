#pragma once
// Real D3D resources exercise fixed-eye history ownership and invalidation.
static void SelectedEyeHistoryTests(ID3D11Device* d,ID3D11DeviceContext* c){
    using namespace afw_compact_trial;
    using afw_compact_work::Eyes;
    Check(!Eyes(0).Valid()&&!Eyes(4).Valid()&&Eyes(3).Size()==2,"eye mask domain");
    for(unsigned eye=0;eye<2;++eye){
        Eyes selected(1u<<eye);Check(selected.First()==eye&&!selected.Contains(1-eye),"eye mask identity");
        auto native=Tex(d,14,5,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
        auto image=Tex(d,7,5,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
        auto destination=Tex(d,7,5,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
        const float color[]{.25f,.5f,.75f,1};c->ClearUnorderedAccessViewFloat(image.uavs[0].Get(),color);
        std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>,2> images;images[eye]=image.texture;
        AlphaHistory alpha;alpha.Begin(10,7,5,selected);
        Check(alpha.Commit(native.texture.Get(),images),"selected alpha commit");alpha.Begin(11,7,5,selected);
        Check(alpha.Import(c,native.texture.Get(),eye,destination.texture.Get()),"selected alpha import");
        Check(!alpha.Import(c,native.texture.Get(),1-eye,destination.texture.Get()),"inactive alpha import rejected");
        Check(SceneComparison::Compare(c,image.texture.Get(),destination.texture.Get())["changedBytes"]==0,"selected alpha pixels exact");
        alpha.Begin(12,7,5,Eyes(1u<<(1-eye)));Check(alpha.Bootstrap(),"eye switch explicitly invalidates alpha");
        Check(!alpha.Import(c,native.texture.Get(),1-eye,destination.texture.Get()),"old eye history cannot become partner history");
        auto exposureNative=Tex(d,2,2,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
        auto exposure=Tex(d,1,2,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
        auto exposureCopy=Tex(d,1,2,1,nullptr,DXGI_FORMAT_R11G11B10_FLOAT);
        images={};images[eye]=exposure.texture;ExposureHistory adaptation;adaptation.Begin(10,7,5,selected);
        Check(adaptation.Commit(exposureNative.texture.Get(),images),"selected exposure commit");adaptation.Begin(11,7,5,selected);
        Check(adaptation.Import(c,exposureNative.texture.Get(),eye,exposureCopy.texture.Get())&&
            !adaptation.Import(c,exposureNative.texture.Get(),1-eye,exposureCopy.texture.Get()),"selected exposure import");
        auto light=Tex(d,7,5,1,nullptr,DXGI_FORMAT_R16_FLOAT);
        auto lightNative=Tex(d,14,5,1,nullptr,DXGI_FORMAT_R16_FLOAT);
        D3D11_TEXTURE2D_DESC zd{};zd.Width=7;zd.Height=5;zd.MipLevels=zd.ArraySize=zd.SampleDesc.Count=1;zd.Format=DXGI_FORMAT_R32_TYPELESS;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> depth,depthNative;HR(d->CreateTexture2D(&zd,nullptr,&depth),"history depth");zd.Width=14;HR(d->CreateTexture2D(&zd,nullptr,&depthNative),"native history depth");
        std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>,2> lights,depths;lights[eye]=light.texture;depths[eye]=depth;
        VolumetricHistory volume;volume.Begin(10,7,5,selected);Check(volume.Commit(lightNative.texture.Get(),depthNative.Get(),lights,depths),"selected volume commit");
        volume.Begin(11,7,5,selected);Check(volume.Matches(lightNative.texture.Get(),depthNative.Get()),"selected volume ready");
        Check(!volume.Import(c,lightNative.texture.Get(),1,1-eye,light.texture.Get()),"inactive volume import rejected");
        VolumetricHistory invalid;invalid.Begin(10,7,5,Eyes(0));Check(!invalid.Commit(lightNative.texture.Get(),depthNative.Get(),{},{}),"empty history cannot commit");
        auto a=Tex(d,14,5,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT),b=Tex(d,14,5,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT);
        auto input=Tex(d,7,5,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT),output=Tex(d,7,5,1,nullptr,DXGI_FORMAT_R16G16B16A16_FLOAT);
        const float zero[4]{};c->ClearUnorderedAccessViewFloat(a.uavs[0].Get(),zero);
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;HR(d->CreateRenderTargetView(b.texture.Get(),nullptr,&view),"water history clear");
        WaterHistory water;Check(water.Begin(10,7,5,{a.texture,b.texture},selected)&&water.Clear(view.Get(),zero),"selected water begin");
        images={};images[eye]=input.texture;
        Check(water.Load(c,a.srv.Get(),images)&&water.Produced(b.texture.Get()),"selected water producer");
        images[eye]=output.texture;Check(water.Commit(images,true),"selected water commit");
        Check(water.Begin(11,7,5,{a.texture,b.texture},selected)&&!water.Bootstrap(),"selected water next frame");
        view.Reset();HR(d->CreateRenderTargetView(a.texture.Get(),nullptr,&view),"water next clear");
        Check(water.Clear(view.Get(),zero)&&water.Matches(b.texture.Get(),a.texture.Get()),"selected water ready");
    }
}
