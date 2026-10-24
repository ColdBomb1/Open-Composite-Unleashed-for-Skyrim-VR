#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>

// Raster displacement, in per-eye UV units (right/down). Recorded when the
// projection is returned, never inferred from a later enable/disable decision.
namespace temporal_projection {
struct Jitter { float x=0, y=0; };
inline std::mutex mutex;
inline Jitter raster[2];
inline void Record(unsigned eye,Jitter j) {
    if (eye>1) return;
    std::lock_guard<std::mutex> lock(mutex); raster[eye]=j;
}
inline Jitter Read(unsigned eye) {
    std::lock_guard<std::mutex> lock(mutex); return eye<2 ? raster[eye] : Jitter{};
}
using Matrix=std::array<double,16>; // row storage, column-vector math
inline Matrix Column(const float* m) {
    Matrix a{}; for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)a[r*4+c]=m[c*4+r];return a;
}
inline Matrix Multiply(const Matrix& a,const Matrix& b) {
    Matrix m{};for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)for(unsigned k=0;k<4;++k)
        m[r*4+c]+=a[r*4+k]*b[k*4+c];return m;
}
inline bool Invert(const Matrix& m,Matrix& result) {
    double a[4][8]{};
    for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c){
        if(!std::isfinite(m[r*4+c]))return false;a[r][c]=m[r*4+c];a[r][c+4]=(r==c);
    }
    for(unsigned c=0;c<4;++c){
        unsigned pivot=c;for(unsigned r=c+1;r<4;++r)if(std::abs(a[r][c])>std::abs(a[pivot][c]))pivot=r;
        if(std::abs(a[pivot][c])<1e-12)return false;
        for(unsigned k=0;k<8;++k)std::swap(a[c][k],a[pivot][k]);
        const double scale=a[c][c];for(double& v:a[c])v/=scale;
        for(unsigned r=0;r<4;++r)if(r!=c){const double s=a[r][c];for(unsigned k=0;k<8;++k)a[r][k]-=s*a[c][k];}
    }
    for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c){
        result[r*4+c]=a[r][c+4];if(!std::isfinite(result[r*4+c]))return false;
    }return true;
}
struct Lens { float nearZ=0,farZ=0,fovY=0; };
// Actual engine projection, including asymmetric VR frusta. FSR's scalar
// vertical FOV encodes focal length (Pyy), not angleUp - angleDown.
inline bool ExtractLens(const float* view,const float* vp,Lens& lens) {
    Matrix inv{};if(!Invert(Column(view),inv))return false;
    const auto p=Multiply(Column(vp),inv);
    if(std::abs(p[14]-1)>5e-4 || std::abs(p[15])>5e-4 || p[0]<=0 || p[5]<=0)return false;
    for(unsigned i:{1u,3u,4u,7u,8u,9u,12u,13u})if(std::abs(p[i])>5e-4)return false;
    const double a=p[10],b=p[11];
    if(a<=1 || b>=0)return false; // supported Skyrim finite, standard-Z projection
    Lens out{float(-b/a),float(b/(1-a)),float(2*std::atan(1/p[5]))};
    if(!std::isfinite(out.nearZ)||!std::isfinite(out.farZ)||!std::isfinite(out.fovY)
        ||out.nearZ<=0||out.farZ<=out.nearZ)return false;
    lens=out;return true;
}
// Both VPs include the external projection jitter. Reconstruct at the actual
// raster sample, then subtract previousRaster-currentRaster from the UV motion.
// PosAdjust is the per-eye renderer origin, in game units.
inline bool ClipToPrevious(const float* current,const float* previous,
    const float* currentOrigin,const float* previousOrigin,float* output) {
    Matrix inv{};if(!Invert(Column(current),inv))return false;
    Matrix shift{};for(unsigned i=0;i<4;++i)shift[i*4+i]=1;
    for(unsigned i=0;i<3;++i){
        shift[i*4+3]=double(currentOrigin[i])-previousOrigin[i];
        if(!std::isfinite(shift[i*4+3]))return false;
    }
    const auto m=Multiply(Column(previous),Multiply(shift,inv));
    for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c){
        output[c*4+r]=float(m[r*4+c]);if(!std::isfinite(output[c*4+r]))return false;
    }return true;
}
}
