#pragma once

// Independent ray/plane solution, including projective yaw and parallax. The
// reference is an analytic surface, never a native partner texture input.
static JSON WaterStabilityCases(ID3D11Device* d, ID3D11DeviceContext* c, const JSON& manifest) {
    namespace fw=afw_finished_world;
    constexpr UINT W=385,H=257,N=W*H,FW=(W+15)/16,FH=(H+15)/16;
    std::vector<uint32_t> old(N),now(N),wet(N,0x00ff0000u);
    std::vector<uint8_t> mask(N);std::vector<float> oldDepth(N),nowDepth(N),zeros(N*2);
    auto signal=[](double x,double y){return 110+18*std::sin(x*.09+y*1.8)+15*std::cos(y*.63-x*.11)+9*std::sin(x*.21+y*.97);};
    auto pack=[](double value){UINT q=UINT(std::clamp(std::round(value),0.,255.));return 0xff000000u|q|(q<<8)|(q<<16);};
    auto quant=[](double z){return float(std::round(z*16777215.)/16777215.);};
    // z=a*x_ndc+b*y_ndc+k. This is a grazing plane with valid D24 depth.
    const double a=.00004,b=.001,k=.99875;
    for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
        old[y*W+x]=pack(signal(x,y));oldDepth[y*W+x]=quant(a*((x+.5)*2/W-1)+b*(1-(y+.5)*2/H)+k);
    }
    auto oc=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,old.data()),nc=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,now.data());
    auto oz=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,oldDepth.data()),nz=Make(d,W,H,DXGI_FORMAT_R32_FLOAT,nowDepth.data());
    auto wm=Make(d,W,H,DXGI_FORMAT_R8G8B8A8_UNORM,wet.data()),pm=Make(d,W,H,DXGI_FORMAT_R8_UINT,mask.data(),1);
    auto mv=Make(d,W,H,DXGI_FORMAT_R32G32_FLOAT,zeros.data(),8);
    std::vector<uint64_t> noFlow(FW*FH);auto flow=Make(d,FW,FH,DXGI_FORMAT_R16G16B16A16_FLOAT,noFlow.data(),8);
    auto cs=Load(manifest.at("historySecondaryWorld").at(0)),cg=Load(manifest.at("historySecondaryWorld").at(1));
    auto hs=Load(manifest.at("historyPrimaryWorld").at(0)),hg=Load(manifest.at("historyPrimaryWorld").at(1));
    auto rs=Load(manifest.at("historyPrimaryResolve"));
    fw::Programs programs{{cs.data(),cs.size()},{cg.data(),cg.size()},{rs.data(),rs.size()},
        {hs.data(),hs.size()},{hg.data(),hg.size()},{rs.data(),rs.size()}};
    programs.cacheUsability=manifest.value("cacheUsability",false);
    fw::World world;Check(world.Prepare(d,programs,W,H),"water stability prepare");
    std::array<float,16> identity{};for(UINT i=0;i<4;++i)identity[i*4+i]=1;
    fw::Parameters p;p.width=p.sourceWidth=W;p.height=p.sourceHeight=H;p.border=8;p.transform=identity;
    auto hp=p;hp.historical=1;
    fw::Images real{nz.view.Get(),nc.view.Get(),pm.view.Get()},history{oz.view.Get(),oc.view.Get(),pm.view.Get(),mv.view.Get(),mv.view.Get()};
    fw::PrimaryEvidence evidence;evidence.historyFirst=true;evidence.cameraToPrevious=identity;
    evidence.motion=mv.view.Get();evidence.player=pm.view.Get();evidence.water=wm.view.Get();evidence.historyWater=wm.view.Get();evidence.materialMotion=flow.view.Get();
    JSON result=JSON::array(),appearance=JSON::array();
    // Separately exercise fine, nearly parallel ripples: these constrain motion
    // across wave fronts much better than motion along them (aperture problem).
    afw_finished_material::Motion material;auto materialCode=Load(manifest.at("materialMotion"));
    Check(material.Prepare(d,{materialCode.data(),materialCode.size()},W,H,manifest.value("cooperativeMaterial",false)),"fine water motion prepare");
    std::vector<float> constant(N,.8f);c->UpdateSubresource(oz.texture.Get(),0,nullptr,constant.data(),W*4,0);
    c->UpdateSubresource(nz.texture.Get(),0,nullptr,constant.data(),W*4,0);
    afw_finished_material::Inputs mi{oz.view.Get(),oc.view.Get(),pm.view.Get(),wm.view.Get(),nz.view.Get(),nc.view.Get(),pm.view.Get(),wm.view.Get()};
    std::vector<float> previousFlow;std::vector<double> previousResidual(N);double colorError=0,colorStepError=0;UINT colorPixels=0,colorSteps=0;
    for(UINT frame=0;frame<17;++frame){
        const double dx=-1.+frame*.125,dy=.65;
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)now[y*W+x]=pack(signal(x+dx,y+dy));
        c->UpdateSubresource(nc.texture.Get(),0,nullptr,now.data(),W*4,0);Check(material.Execute(identity,mi),"fine water motion execute");
        auto bytes=Pixels(d,c,material.Texture());std::vector<float> field(FW*FH*4);
        for(UINT i=0;i<field.size();++i){uint16_t v;memcpy(&v,bytes.data()+2*i,2);field[i]=DirectX::PackedVector::XMConvertHalfToFloat(v);}
        double error=0,step=0;UINT total=0,admitted=0;double confidence=0;
        for(UINT y=2;y<FH-2;++y)for(UINT x=2;x<FW-2;++x){UINT i=(y*FW+x)*4;++total;confidence+=field[i+2];
            if(field[i+2]>.1){++admitted;error+=std::pow(field[i]-dx,2)+std::pow(field[i+1]-dy,2);}
            if(!previousFlow.empty())step+=std::pow(field[i]*field[i+2]-previousFlow[i]*previousFlow[i+2]-.125,2)+
                std::pow(field[i+1]*field[i+2]-previousFlow[i+1]*previousFlow[i+2],2);
        }
        JSON e={{"frame",frame},{"confidence",confidence/total},{"accepted",admitted},{"nodes",total},
            {"flowRMSE",std::sqrt(error/std::max(admitted,1u))},{"weightedStepRMSE",std::sqrt(step/total)}};
        appearance.push_back(e);std::cout<<e.dump()<<std::endl;previousFlow=std::move(field);
        evidence.materialMotion=material.View();
        Check(world.Execute(p,real,&hp,&history,nullptr,nullptr,&evidence),"fine ripple color execute");
        auto color=Pixels(d,c,world.Color()->texture.Get());
        for(UINT y=40;y<H-40;++y)for(UINT x=40;x<W-40;++x){UINT i=y*W+x;
            double residual=color[i*4]-signal(x+dx,y+dy);colorError+=residual*residual;++colorPixels;
            if(frame){colorStepError+=std::pow(residual-previousResidual[i],2);++colorSteps;}
            previousResidual[i]=residual;
        }
    }
    c->UpdateSubresource(oz.texture.Get(),0,nullptr,oldDepth.data(),W*4,0);
    evidence.materialMotion=flow.view.Get();
    for(bool animate:{false,true})for(double center:{-.18,0.,.18})for(double parallax:{0.,80.}){
        double error=0,stepError=0;UINT count=0,steps=0,missing=0;
        std::vector<double> last(N);std::vector<uint8_t> lastValid(N);
        for(UINT frame=0;frame<13;++frame){
            double angle=center+frame*.001,co=std::cos(angle),si=std::sin(angle);
            // Apply x += parallax*(1-z), then yaw. z' retains a far plane of 1.
            const double m[16]={co,0,-co*parallax,co*parallax-si,
                0,1,0,0, si,0,1-si*parallax,si*parallax+co-1, si,0,-si*parallax,si*parallax+co};
            for(UINT i=0;i<16;++i)hp.transform[i]=float(m[i]);
            double h[9]{};for(UINT j=0;j<3;++j){UINT row=j==2?3:j;
                h[j*3]=m[row*4]+a*m[row*4+2];h[j*3+1]=m[row*4+1]+b*m[row*4+2];h[j*3+2]=m[row*4+3]+k*m[row*4+2];}
            std::vector<double> expected(N);std::vector<uint8_t> valid(N);
            for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){
                UINT i=y*W+x;double tx=(x+.5)*2/W-1,ty=1-(y+.5)*2/H;
                double aa=h[0]-tx*h[6],bb=h[1]-tx*h[7],cc=tx*h[8]-h[2];
                double dd=h[3]-ty*h[6],ee=h[4]-ty*h[7],ff=ty*h[8]-h[5],det=aa*ee-bb*dd;
                double sx=(cc*ee-bb*ff)/det,sy=(aa*ff-cc*dd)/det,sz=a*sx+b*sy+k;
                double px=(sx+1)*W*.5-.5,py=(1-sy)*H*.5-.5,weight=m[12]*sx+m[13]*sy+m[14]*sz+m[15];
                nowDepth[i]=quant((m[8]*sx+m[9]*sy+m[10]*sz+m[11])/weight);
                expected[i]=signal(px+(animate?-1.+frame*.125:0),py+(animate?.65:0));now[i]=pack(expected[i]);
                valid[i]=x>24&&x<W-24&&y>24&&y<100&&px>24&&px<W-24&&py>24&&py<H-24;
            }
            c->UpdateSubresource(nc.texture.Get(),0,nullptr,now.data(),W*4,0);c->UpdateSubresource(nz.texture.Get(),0,nullptr,nowDepth.data(),W*4,0);
            if(animate){Check(material.Execute(hp.transform,mi),"oblique ripple motion execute");evidence.materialMotion=material.View();}
            else evidence.materialMotion=flow.view.Get();
            Check(world.Execute(p,real,&hp,&history,nullptr,nullptr,&evidence),"projective water stability execute");
            auto output=Pixels(d,c,world.HistoryColor()->texture.Get());
            for(UINT i=0;i<N;++i)if(valid[i]){
                ++count;if(!output[i*4+3]){++missing;lastValid[i]=0;continue;}
                double residual=output[i*4]-expected[i];error+=residual*residual;
                if(lastValid[i]){stepError+=std::pow(residual-last[i],2);++steps;}
                last[i]=residual;lastValid[i]=1;
            }else lastValid[i]=0;
        }
        JSON entry={{"animated",animate},{"yaw",center},{"parallax",parallax},{"frames",13},{"pixels",count},{"historyMissing",missing},
            {"spatialRMSE",std::sqrt(error/std::max(count-missing,1u))},{"temporalResidualRMSE",std::sqrt(stepError/std::max(steps,1u))}};
        std::cout<<entry.dump()<<std::endl;result.push_back(entry);
    }
    JSON rippleColor={{"spatialRMSE",std::sqrt(colorError/colorPixels)},{"temporalResidualRMSE",std::sqrt(colorStepError/colorSteps)}};
    std::cout<<"fine ripple color "<<rippleColor.dump()<<std::endl;
    c->ClearState();return {{"nativeTargetInputs",0},{"materialMotionDisabledForGeometryIsolation",true},{"cases",result},{"fineRipples",appearance},{"fineRippleColor",rippleColor}};
}
