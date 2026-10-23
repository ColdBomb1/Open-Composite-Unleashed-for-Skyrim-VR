// Bounded, non-recursive reconstruction of unobserved color. Only original
// reconstructed samples are donors. Alpha 64 labels estimates, never history
// or current-real evidence. Known output pixels are unchanged by this stage.
static const int2 RepairAxes[4] = { int2(1,0), int2(0,1), int2(1,1), int2(1,-1) };
static const int RepairSteps[8] = { 1,2,3,4,6,8,12,16 };
bool InsideRepair(int2 p, uint2 size) { return all(p >= 0) && all(p < int2(size)); }
bool RepairPlayer(int2 p, float z, out float4 color) {
    uint w,h;playerDepth.GetDimensions(w,h);uint2 size=uint2(w,h);
    color=0;float best=1e9;
    [unroll]for(int axis=0;axis<4;++axis)[unroll]for(int sign=-1;sign<=1;sign+=2) {
        int2 direction=RepairAxes[axis]*sign;
        [loop]for(int step=0;step<8;++step) {
            int r=RepairSteps[step];float distance=r*length(float2(direction));
            if(distance>=best)break;
            int2 q=p+direction*r;if(!InsideRepair(q,size))break;
            float d=playerDepth[q];if(d>=1 || !isfinite(d))break;
            float4 sample=playerColor[q];if(sample.a<.49)continue;
            // Stay on a continuous part of the reconstructed player surface.
            // Check the whole short path, not just its endpoints: a depth gap
            // between two fingers must not carry color from the other finger.
            bool connected=true;
            [loop]for(int k=1;k<=r;++k) {
                float actual=playerDepth[p+direction*k],expected=lerp(z,d,float(k)/r);
                if(actual>=1 || !isfinite(actual) || abs(actual-expected)>2.4e-7+.01*max(1-expected,0)) {connected=false;break;}
            }
            if(connected){color=float4(sample.rgb,64.0/255);best=distance;}
            break;
        }
    }
    return color.a>0;
}
