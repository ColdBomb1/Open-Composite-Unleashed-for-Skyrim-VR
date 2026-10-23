#include "../DrvOpenXR/AFWSourceVisibility.h"
#include <iostream>
#include <stdexcept>
using namespace afw_source_visibility;
uint64_t checks=0;
void Check(bool condition,const char* message){++checks;if(!condition)throw std::runtime_error(message);}
Mask Ellipse(const afw_finished_eye::Fov& f){
    Mask m;const double cx=(f.left+f.right)*.5,cy=(f.down+f.up)*.5;
    m.vertices.push_back({cx,cy});
    for(unsigned i=0;i<32;++i){const double a=i*6.283185307179586/32;
        m.vertices.push_back({cx+(f.right-f.left)*.5*std::cos(a),cy+(f.up-f.down)*.5*std::sin(a)});}
    for(unsigned i=1;i<=32;++i){m.indices.push_back(0);m.indices.push_back(i);m.indices.push_back(i%32+1);}return m;
}
bool InTriangle(Point p,Point a,Point b,Point c){
    const double x=Cross(a,b,p),y=Cross(b,c,p),z=Cross(c,a,p);
    return (x>1e-12&&y>1e-12&&z>1e-12)||(x<-1e-12&&y<-1e-12&&z<-1e-12);
}
// Independent direct projection at arbitrary finite depth (the planner only
// projects endpoints). Exercise canted views and forward/lateral translations.
Point Reference(Point p,const std::array<double,16>& m,double z,const afw_finished_eye::Fov& f){
    const double x=m[0]*p.x*z+m[1]*p.y*z-m[2]*z+m[3];
    const double y=m[4]*p.x*z+m[5]*p.y*z-m[6]*z+m[7];
    const double forward=-(m[8]*p.x*z+m[9]*p.y*z-m[10]*z+m[11]);
    return {(x/forward-f.left)/(f.right-f.left),(f.up-y/forward)/(f.up-f.down)};
}
int main()try{
    const std::array<afw_finished_eye::Fov,2> f{{{-1.425589442,.899945378,.956466734,-1.337132454},
                                               {-.919589460,1.401261210,.963111043,-1.339771628}}};
    const std::array<Mask,2> masks{Ellipse(f[0]),Ellipse(f[1])};
    std::array<double,16> identity{};for(unsigned i=0;i<4;++i)identity[i*4+i]=1;
    double smallest=1,largest=0;unsigned cases=0;
    for(unsigned eye:{0u,1u})for(double ipd:{.055,.06146,.075})for(double yaw:{-.015,0.,.015})for(unsigned size:{2492u,3560u}){
        const double a=eye?-yaw:yaw,c=std::cos(a),s=std::sin(a),side=eye?-1.:1.;
        const std::array<double,16> m{c,0,s,side*ipd,0,1,0,.001,-s,0,c,.003,0,0,0,1};
        afw_finished_eye::Canvas canvas;
        Check(afw_finished_eye::Plan(f[eye],f[1-eye],m,5./27.,size,size,.02,16384,canvas),"source canvas rejected");
        const double halo=std::ceil((std::min)(canvas.width,canvas.height)*.02);
        Plan plan;Check(Build(masks,f,m,eye,5./27.,canvas,halo,plan),"union rejected");
        Check(!plan.hiddenTriangles.empty()&&plan.hiddenFraction>0&&plan.hiddenFraction<.5,"invalid hidden area");
        double area=0;for(size_t t=0;t<plan.hiddenTriangles.size();t+=3){
            const auto p=plan.hiddenTriangles[t],q=plan.hiddenTriangles[t+1],r=plan.hiddenTriangles[t+2];
            for(auto v:{p,q,r})Check(Finite(v)&&v.x>=-1e-12&&v.x<=1+1e-12&&v.y>=-1e-12&&v.y<=1+1e-12,"hidden vertex outside source");
            area+=std::abs(Cross(p,q,r))*.5;
            Check(!Contains(plan.visibleHull,{(p.x+q.x+r.x)/3,(p.y+q.y+r.y)/3}),"hidden triangle consumes union");
        }
        Check(std::abs(area-plan.hiddenFraction)<1e-10,"hidden triangle area differs");
        // Sample the original visible triangles, not the resulting hull.
        for(unsigned physical=0;physical<2;++physical){const auto& mask=masks[physical];const auto& transform=physical==eye?identity:m;
            for(size_t i=0;i<mask.indices.size();i+=3){auto p=mask.vertices[mask.indices[i]],q=mask.vertices[mask.indices[i+1]],r=mask.vertices[mask.indices[i+2]];
                for(unsigned u=0;u<=4;++u)for(unsigned v=0;v<=4-u;++v){
                    const double x=u/4.,y=v/4.;Point ray{p.x*(1-x-y)+q.x*x+r.x*y,p.y*(1-x-y)+q.y*x+r.y*y};
                    for(double depth:{5./27.,.186,.2,.3,.5,1.,10.,1000.,1e12}){
                        const auto point=Reference(ray,transform,depth,canvas.render);
                        for(double dx:{-halo/canvas.width,halo/canvas.width})for(double dy:{-halo/canvas.height,halo/canvas.height})
                            Check(Contains(plan.visibleHull,{point.x+dx,point.y+dy}),"finite depth/filter tap lost");
                    }
                }
            }
        }
        // Grid quadrature checks partition coverage and triangle overlap.
        unsigned hidden=0;for(unsigned y=0;y<80;++y)for(unsigned x=0;x<80;++x){Point p{(x+.5)/80,(y+.5)/80};unsigned count=0;
            for(size_t i=0;i<plan.hiddenTriangles.size();i+=3)count+=InTriangle(p,plan.hiddenTriangles[i],plan.hiddenTriangles[i+1],plan.hiddenTriangles[i+2]);
            Check(count<=1,"hidden triangles overlap");if(count){++hidden;Check(!Contains(plan.visibleHull,p),"hidden pixel touches visible union");}
            else Check(Contains(plan.visibleHull,p,1e-10),"mask partition has a hole");
        }
        Check(std::abs(double(hidden)/6400-plan.hiddenFraction)<.006,"mask raster area differs");
        Plan full;Check(Build(masks,f,m,eye,5./27.,canvas,canvas.width*2,full)&&full.hiddenFraction==0&&full.hiddenTriangles.empty(),"large filter halo not conservative");
        smallest=(std::min)(smallest,plan.hiddenFraction);largest=(std::max)(largest,plan.hiddenFraction);++cases;
    }
    afw_finished_eye::Canvas canvas;Check(afw_finished_eye::Plan(f[0],f[1],identity,.185,100,100,0,16384,canvas),"fixture canvas");
    Plan invalid;auto missing=masks;missing[1].indices.clear();
    Check(!Build(missing,f,identity,0,.185,canvas,1,invalid),"missing partner mask accepted");
    auto corrupt=masks;corrupt[0].indices[0]=UINT32_MAX;
    Check(!Build(corrupt,f,identity,0,.185,canvas,1,invalid),"bad mask index accepted");
    corrupt=masks;corrupt[0].vertices[1].x=std::numeric_limits<double>::quiet_NaN();
    Check(!Build(corrupt,f,identity,0,.185,canvas,1,invalid),"nonfinite mask accepted");
    auto reversed=identity;reversed[10]=-1;
    Check(!Build(masks,f,reversed,0,.185,canvas,1,invalid),"nonpositive forward accepted");
    Check(!Build(masks,f,identity,0,0,canvas,1,invalid),"zero minimum depth accepted");
    Check(!Build(masks,f,identity,0,.185,canvas,-1,invalid),"negative filter halo accepted");
    Check(invalid.hiddenTriangles.empty()&&invalid.visibleHull.empty()&&invalid.hiddenFraction==0,"rejection retains mask");
    std::cout<<"SOURCE VISIBILITY GEOMETRY PASS cases="<<cases<<" checks="<<checks<<" minHiddenFraction="<<smallest<<" maxHiddenFraction="<<largest
             <<" bothPhysicalEyes=1 depthSweep=near_to_infinity filterHalo=explicit syntheticMasks=1 runtimeRenderingChanges=0\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
