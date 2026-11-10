// CSX 3.20.1 (3af627ea3bea35f15f676f19cee57feee991d454),
// ShaderCache::GetWaterShaderDefines and WaterShaderFlags. These 52 descriptors
// failed with X4578 in the 2026-11-09 CSX.log. Match the loaded feature macros,
// including Adaptive Balance, and verify native bytecode for BOTH shader stages.
// Adaptive Balance owns water PS b7; the old AFW control cannot share that slot.
static void AppendAdaptiveBalanceWaterVariants(std::vector<Variant>& variants)
{
    static constexpr uint32_t descriptors[]{
        0x3803,0x3043,0x2843,0x1843,0x3801,0x3802,0x3041,0x3042,
        0x3003,0x2842,0x2803,0x2841,0x2043,0x1842,0x1841,0x843,
        0x1043,0x1803,0x3800,0x3040,0x3002,0x3001,0x2802,0x2840,
        0x2801,0x2042,0x2041,0x2003,0x1840,0x1041,0x1801,0x1802,
        0x1042,0x1003,0x841,0x803,0x842,0x3000,0x2800,0x2040,
        0x2002,0x2001,0x1001,0x1800,0x840,0x1040,0x1002,0x802,
        0x801,0x1000,0x800,0x2000
    };
    static constexpr const char* bitFlags[]{
        "VC","NORMAL_TEXCOORD","REFLECTIONS","REFRACTIONS","DEPTH",
        "INTERIOR","WADING","VERTEX_ALPHA_DEPTH","CUBEMAP","FLOWMAP","BLEND_NORMALS"
    };
    static constexpr const char* lightCounts[]{
        "NUM_SPECULAR_LIGHTS=0","NUM_SPECULAR_LIGHTS=1","NUM_SPECULAR_LIGHTS=2","NUM_SPECULAR_LIGHTS=3",
        "NUM_SPECULAR_LIGHTS=4","NUM_SPECULAR_LIGHTS=5","NUM_SPECULAR_LIGHTS=6","NUM_SPECULAR_LIGHTS=7"
    };
    for(auto descriptor:descriptors){
        Variant v{"Water.hlsl",128,{
            "WATER","FOG","SPECULAR","ADAPTIVE_BALANCE","CLOUD_SHADOWS",
            "DYNAMIC_CUBEMAPS","IBL","ISL","LIGHT_LIMIT_FIX","LOD_BLENDING",
            "SCREEN_SPACE_SHADOWS","SKYLIGHTING","SSS","TERRAIN_BLENDING",
            "TERRAIN_SHADOWS","UNIFIED_WATER","VOLUMETRIC_SHADOWS","WATER_EFFECTS","WETTERNESS"
        }};
        auto technique=(descriptor>>11)&15;
        Check(technique<8,"water fixture must be a specular technique");
        v.flags.push_back(lightCounts[technique]);
        for(unsigned bit=0;bit<11;++bit)if(descriptor&(1u<<bit))v.flags.push_back(bitFlags[bit]);
        variants.push_back(v);
    }
    // Keep the exclusion symmetric even where the PS compiler can optimize b7
    // away (zero point lights), and when Light Limit Fix is disabled.
    variants.push_back({"Water.hlsl",128,{"WATER","FOG","SPECULAR","ADAPTIVE_BALANCE","NUM_SPECULAR_LIGHTS=0"}});
    variants.push_back({"Water.hlsl",128,{"WATER","FOG","SPECULAR","ADAPTIVE_BALANCE","NUM_SPECULAR_LIGHTS=1"}});
}
