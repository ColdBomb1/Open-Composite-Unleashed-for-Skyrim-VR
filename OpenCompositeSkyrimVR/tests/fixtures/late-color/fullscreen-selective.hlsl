// Offline candidate only. The preceding tone pass must retain the one-pixel
// sampling halo. Final output itself needs only the real eye and native hands.
#define main OriginalMain
#include "ISFullScreenVR.hlsl"
#undef main
Texture2D<uint> AFWCoverage:register(t126);
cbuffer AFWControl:register(b13){uint AFWWidth,AFWHeight,AFWRealEye,AFWEnabled;}
PS_OUTPUT main(PS_INPUT input){
    if(AFWEnabled){
        int2 p=int2(input.Position.xy);
        bool realEye=AFWRealEye==0?p.x<int(AFWWidth/2):p.x>=int(AFWWidth/2);
        if(!realEye&&AFWCoverage.Load(int3(p,0))!=255)discard;
    }
    return OriginalMain(input);
}
