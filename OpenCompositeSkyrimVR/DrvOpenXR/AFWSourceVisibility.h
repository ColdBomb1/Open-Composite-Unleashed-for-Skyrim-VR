#pragma once
#include "AFWFinishedEyeFrustum.h"
#include <vector>

namespace afw_source_visibility {
// Offline planning only. A geometric union is not permission to omit shading:
// the caller must separately certify post-filter, exposure, transparency,
// runtime-mask lifetime and engine stencil ownership before using any mesh.
struct Point {double x=0,y=0;};
struct Mask {std::vector<Point> vertices;std::vector<uint32_t> indices;};
struct Plan {
    std::vector<Point> visibleHull; // Source texture UV, counterclockwise.
    std::vector<Point> hiddenTriangles;
    double hiddenFraction=0;
};
inline double Cross(Point a,Point b,Point c){return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);}
inline bool Finite(Point p){return std::isfinite(p.x)&&std::isfinite(p.y);}
inline std::vector<Point> Hull(std::vector<Point> p){
    std::sort(p.begin(),p.end(),[](Point a,Point b){return a.x<b.x||(a.x==b.x&&a.y<b.y);});
    p.erase(std::unique(p.begin(),p.end(),[](Point a,Point b){return a.x==b.x&&a.y==b.y;}),p.end());
    if(p.size()<3)return {};
    std::vector<Point> h(p.size()*2);size_t n=0;
    for(auto q:p){while(n>=2&&Cross(h[n-2],h[n-1],q)<=0)--n;h[n++]=q;}
    const size_t lower=n;
    for(size_t i=p.size()-1;i-->0;){auto q=p[i];while(n>lower&&Cross(h[n-2],h[n-1],q)<=0)--n;h[n++]=q;}
    h.resize(n-1);return h;
}
inline bool Contains(const std::vector<Point>& hull,Point p,double epsilon=1e-12){
    if(hull.size()<3||!Finite(p))return false;
    for(size_t i=0;i<hull.size();++i)if(Cross(hull[i],hull[(i+1)%hull.size()],p)<-epsilon)return false;
    return true;
}
// Clip a convex polygon to a half-plane. Hidden polygons are produced from
// disjoint successive partitions of the unit square, never overlapping masks.
inline std::vector<Point> Clip(const std::vector<Point>& p,Point a,Point b,bool inside){
    std::vector<Point> result;if(p.empty())return result;
    auto distance=[&](Point q){return Cross(a,b,q)*(inside?1.:-1.);};
    Point previous=p.back();double pd=distance(previous);
    for(auto current:p){const double cd=distance(current);
        if((pd>=0)!=(cd>=0)){
            const double t=pd/(pd-cd);
            result.push_back({previous.x+t*(current.x-previous.x),previous.y+t*(current.y-previous.y)});
        }
        if(cd>=0)result.push_back(current);
        previous=current;pd=cd;
    }
    return result;
}
inline double Area(const std::vector<Point>& p){
    double a=0;for(size_t i=0;i<p.size();++i){auto x=p[i],y=p[(i+1)%p.size()];a+=x.x*y.y-x.y*y.x;}return std::abs(a)*.5;
}
inline bool Project(Point p,const std::array<double,16>& matrix,double depth,bool infinite,
                    const afw_finished_eye::Fov& source,Point& output){
    const double z=infinite?1.:depth,w=infinite?0.:1.;
    const std::array<double,4> v{p.x*z,p.y*z,-z,w};std::array<double,3> q{};
    for(unsigned r=0;r<3;++r)for(unsigned c=0;c<4;++c)q[r]+=matrix[r*4+c]*v[c];
    if(!std::isfinite(q[2])||q[2]>=-1e-9)return false;
    output={(q[0]/-q[2]-source.left)/(source.right-source.left),
            (source.up-q[1]/-q[2])/(source.up-source.down)};
    return Finite(output);
}
inline bool Build(const std::array<Mask,2>& masks,const std::array<afw_finished_eye::Fov,2>& display,
                  const std::array<double,16>& partnerToSource,unsigned eye,double minimumDepth,
                  const afw_finished_eye::Canvas& canvas,double filterHaloPixels,Plan& output){
    output={};
    if(eye>1||!afw_finished_eye::Valid(canvas.render)||!canvas.width||!canvas.height||
        !std::isfinite(minimumDepth)||minimumDepth<=0||!std::isfinite(filterHaloPixels)||filterHaloPixels<0||
        !afw_finished_eye::Valid(display[0])||!afw_finished_eye::Valid(display[1]))return false;
    for(double v:partnerToSource)if(!std::isfinite(v))return false;
    if(std::abs(partnerToSource[12])+std::abs(partnerToSource[13])+std::abs(partnerToSource[14])>1e-10||
        std::abs(partnerToSource[15]-1)>1e-10)return false;
    std::array<double,16> identity{};for(unsigned i=0;i<4;++i)identity[i*4+i]=1;
    std::vector<Point> rays;
    for(unsigned physical=0;physical<2;++physical){
        const auto& mask=masks[physical];const auto& f=display[physical];
        if(mask.indices.empty()||mask.indices.size()%3||mask.vertices.size()<3||mask.indices.size()>1000000)return false;
        const auto& matrix=physical==eye?identity:partnerToSource;
        for(size_t i=0;i<mask.indices.size();i+=3){
            Point tri[3];for(unsigned j=0;j<3;++j){
                const auto index=mask.indices[i+j];if(index>=mask.vertices.size())return false;
                tri[j]=mask.vertices[index];
                if(!Finite(tri[j])||tri[j].x<f.left-1e-6||tri[j].x>f.right+1e-6||
                    tri[j].y<f.down-1e-6||tri[j].y>f.up+1e-6)return false;
            }
            if(std::abs(Cross(tri[0],tri[1],tri[2]))<=1e-15)return false;
            for(auto p:tri)for(bool infinite:{false,true}){
                Point q;if(!Project(p,matrix,minimumDepth,infinite,canvas.render,q))return false;
                // One source texel in addition to the explicit filter support
                // covers bilinear sampling and conservative raster rounding.
                const double dx=(filterHaloPixels+1)/canvas.width,dy=(filterHaloPixels+1)/canvas.height;
                for(double x:{-dx,dx})for(double y:{-dy,dy})rays.push_back({q.x+x,q.y+y});
            }
        }
    }
    auto hull=Hull(std::move(rays));if(hull.size()<3)return false;
    std::vector<Point> remaining{{0,0},{1,0},{1,1},{0,1}},triangles;
    double hiddenArea=0;
    for(size_t i=0;i<hull.size()&&!remaining.empty();++i){
        const auto a=hull[i],b=hull[(i+1)%hull.size()];
        auto hidden=Clip(remaining,a,b,false);hiddenArea+=Area(hidden);
        for(size_t j=1;j+1<hidden.size();++j)if(std::abs(Cross(hidden[0],hidden[j],hidden[j+1]))>1e-15){
            triangles.push_back(hidden[0]);triangles.push_back(hidden[j]);triangles.push_back(hidden[j+1]);
        }
        remaining=Clip(remaining,a,b,true);
    }
    if(!std::isfinite(hiddenArea)||hiddenArea<0||hiddenArea>1+1e-10)return false;
    output.visibleHull=std::move(hull);output.hiddenTriangles=std::move(triangles);
    output.hiddenFraction=(std::min)(1.,hiddenArea);return true;
}
}
