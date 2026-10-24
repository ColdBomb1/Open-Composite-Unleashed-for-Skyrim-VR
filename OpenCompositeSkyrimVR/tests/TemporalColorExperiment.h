// Offline color-contract experiment only. This cannot recover pre-tonemap HDR.
// Decode the SAME quantized sRGB image into linear FP16, evaluate HDR mode, then
// encode the result back to sRGB for comparison with the original LDR path.
static float ProbeHalfToFloat(uint16_t bits) {
    const int exponent=(bits>>10)&31,mantissa=bits&1023;
    const float value=exponent==0?std::ldexp(float(mantissa),-24):
        exponent==31?(mantissa?NAN:INFINITY):std::ldexp(float(mantissa+1024),exponent-25);
    return bits&0x8000?-value:value;
}
static std::vector<uint16_t> ProbeLinearPixels(const std::vector<uint8_t>& pixels) {
    static const auto lut=[](){std::array<uint16_t,256> values{};
        for(unsigned i=0;i<256;++i){const float s=i/255.f;values[i]=MotionHalf(s<=.04045f?s/12.92f:std::pow((s+.055f)/1.055f,2.4f));}
        return values;}();
    std::vector<uint16_t> result(pixels.size());
    for(size_t n=0;n<pixels.size();++n)result[n]=n%4==3?MotionHalf(pixels[n]/255.f):lut[pixels[n]];
    return result;
}
static ComPtr<ID3D11Texture2D> ProbeLinearTexture(ID3D11Device* dev,ID3D11DeviceContext* ctx,ID3D11Texture2D* color) {
    D3D11_TEXTURE2D_DESC d{};color->GetDesc(&d);
    auto linear=ProbeLinearPixels(Readback(dev,ctx,color));
    return Texture(dev,d.Width,d.Height,DXGI_FORMAT_R16G16B16A16_FLOAT,linear.data(),d.Width*8);
}
static std::vector<uint8_t> ProbeReadbackSRGB(ID3D11Device* dev,ID3D11DeviceContext* ctx,ID3D11Texture2D* texture) {
    static const auto encode=[](){std::array<uint8_t,65536> lut{};
        for(unsigned i=0;i<lut.size();++i){float v=ProbeHalfToFloat(uint16_t(i));if(!std::isfinite(v))v=0;
            v=std::clamp(v,0.f,1.f);const float s=v<=.0031308f?v*12.92f:1.055f*std::pow(v,1.f/2.4f)-.055f;
            lut[i]=uint8_t(std::clamp(std::lround(s*255.f),0l,255l));}return lut;}();
    D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);Require(d.Format==DXGI_FORMAT_R16G16B16A16_FLOAT,"Probe HDR output format");
    d.Usage=D3D11_USAGE_STAGING;d.BindFlags=d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> read;Check(dev->CreateTexture2D(&d,nullptr,&read));ctx->CopyResource(read.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE m{};Check(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&m));
    std::vector<uint8_t> result(size_t(d.Width)*d.Height*4,255);bool finite=true;
    for(unsigned y=0;y<d.Height;++y){const auto* row=reinterpret_cast<const uint16_t*>(static_cast<uint8_t*>(m.pData)+size_t(y)*m.RowPitch);
        for(unsigned x=0;x<d.Width;++x)for(unsigned c=0;c<3;++c){
            const auto bits=row[x*4+c];finite=finite&&((bits&0x7c00)!=0x7c00);
            result[(size_t(y)*d.Width+x)*4+c]=encode[bits];
        }
    }
    ctx->Unmap(read.Get(),0);Require(finite,"Nonfinite HDR output");return result;
}
