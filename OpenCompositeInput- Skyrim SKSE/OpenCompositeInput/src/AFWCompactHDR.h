#pragma once
#include <d3d11.h>
#include <algorithm>
#include <string_view>

namespace afw_compact_trial {
// Native HDR reductions round UP at each level. Odd widths have one shared
// centre column in the diagnostic eye crops; do not truncate that column or
// normalize the quad to a different sampling grid.
inline bool HDRSize(UINT rootWidth,UINT rootHeight,UINT target,UINT& width,UINT& height){
    if(target>=26&&target<=30){
        width=rootWidth;height=rootHeight;
        for(UINT i=26;i<=target;++i){width=(width+3)/4;height=(height+3)/4;}
        return width>=2&&height>0;
    }
    if(target==31||target==33){width=height=2;return true;}
    return false;
}
inline bool BloomPass(std::string_view name){return name=="bloom_vertical"||name=="bloom_horizontal";}
inline bool BloomSize(UINT rootWidth,UINT rootHeight,UINT target,UINT& width,UINT& height){
    if(target!=22&&target!=24)return false;
    width=rootWidth/4;height=rootHeight/4;return width>=2&&height>0;
}
inline bool HDRPass(std::string_view name){return name=="hdr_color"||name=="hdr_luminance"||name=="hdr_reduce"||name=="hdr_adapt";}
inline bool HDRLink(std::string_view name,UINT source,UINT output){
    // Water scenes can feed main color directly; other paths first resolve
    // into target2. Both still require the bound source's owned valid image.
    return (name=="hdr_color"&&(source==1||source==2)&&output==26)||
        (name=="hdr_luminance"&&source==26&&output==27)||
        (name=="hdr_reduce"&&source>=27&&source<=29&&output==source+1)||
        (name=="hdr_adapt"&&source==30&&(output==31||output==33));
}
}
