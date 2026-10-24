// CPU research reference only: not a production resolve or a DLSS history reset.
// The analytic scene has fronto-parallel planes with no radial motion. Consequently
// current view depth is also expected previous depth. Real geometry needs matrix
// reprojection and dynamic objects need a separate depth-motion validity test.
static std::vector<uint8_t> ProbeRectify(const std::vector<uint8_t>& output,
    const std::vector<uint8_t>& color,const std::vector<float>& depth,
    const std::vector<float>& previousDepth,const std::vector<float>& motionPixels,
    unsigned w,unsigned h,unsigned ow,unsigned oh,float jx,float jy,float pjx,float pjy,
    uint64_t& selected,uint64_t& changed)
{
    auto result=output;selected=changed=0;
    if(previousDepth.empty())return result;
    for(unsigned y=0;y<oh;++y)for(unsigned x=0;x<ow;++x){
        const double sx=(x+.5)*w/ow-.5+jx,sy=(y+.5)*h/oh-.5+jy;
        if(sx<0||sy<0||sx>=w-1||sy>=h-1)continue;
        const unsigned ix=unsigned(sx),iy=unsigned(sy);const size_t n=size_t(iy)*w+ix;
        const size_t taps[]{n,n+1,n+w,n+w+1};
        float nearZ=depth[n],farZ=nearZ,mv=motionPixels[n];bool coherent=true;
        for(auto t:taps){nearZ=std::min(nearZ,depth[t]);farZ=std::max(farZ,depth[t]);coherent&=std::abs(motionPixels[t]-mv)<1e-5f;}
        if(!coherent||farZ>=nearZ*1.02f)continue;
        const double px=(x+.5+mv)*w/ow-.5+pjx,py=(y+.5)*h/oh-.5+pjy;
        if(px<0||py<0||px>=w-1||py>=h-1)continue;
        const size_t pn=size_t(unsigned(py))*w+unsigned(px);
        const float oldFar=std::max({previousDepth[pn],previousDepth[pn+1],previousDepth[pn+w],previousDepth[pn+w+1]});
        if(oldFar>=nearZ*.96f)continue;
        ++selected;bool modified=false;const size_t out=(size_t(y)*ow+x)*4;
        for(unsigned c=0;c<3;++c){
            int lo=255,hi=0;for(auto t:taps){lo=std::min(lo,int(color[t*4+c]));hi=std::max(hi,int(color[t*4+c]));}
            result[out+c]=uint8_t(std::clamp(int(output[out+c]),std::max(0,lo-1),std::min(255,hi+1)));
            modified|=result[out+c]!=output[out+c];
        }
        changed+=modified;
    }
    return result;
}
