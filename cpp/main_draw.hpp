#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstddef>

namespace rdc::main_draw {
struct Clip {float x,y,z,w;};
struct Point {float x,y,z;};
struct Hit {uint32_t eid,tri; float depth;}; // tri is one-based; eid!=0 && tri==0 means a verified depth writer but no matched triangle.
static_assert(sizeof(Point)==12 && sizeof(Hit)==12);
inline bool cameraVertex(Clip c,const float* p,Point& out) {
    if(!std::isfinite(c.w)||!std::isfinite(c.x)||!std::isfinite(c.y)||!std::isfinite(c.z)||
       std::abs(double(c.z)-(double(p[4])*c.w+p[5]))>std::max(.0005,std::abs(double(c.z))*.0002))return false;
    out={(c.x-p[2]*c.w)/p[0],(c.y-p[3]*c.w)/p[1],c.w};
    return std::isfinite(out.x)&&std::isfinite(out.y)&&std::isfinite(out.z);
}
inline bool foreground(float finalZ,float naniteZ){
    return std::isfinite(finalZ)&&finalZ<=1.f&&finalZ>naniteZ+std::max(1.e-8f,naniteZ*.00001f);
}
// Position/depth agreement at native pixel centres, not the RGB output resolution.
// No ownership is invented at clipped/ambiguous edges. Depth is affine in screen space.
template<class F> void rasterWitness(const Clip* c,int w,int h,uint64_t& budget,F witness) {
    double x[3],y[3],z[3];
    for(int k=0;k<3;++k){if(c[k].w<=.0001f)return;
        x[k]=(.5+.5*double(c[k].x)/c[k].w)*w-.5;
        y[k]=(.5-.5*double(c[k].y)/c[k].w)*h-.5;z[k]=double(c[k].z)/c[k].w;}
    auto lo=[](auto a,int n){return int(std::clamp(std::ceil(std::min({a[0],a[1],a[2]})),0.,double(n)));};
    auto hi=[](auto a,int n){return int(std::clamp(std::floor(std::max({a[0],a[1],a[2]})),-1.,double(n-1)));};
    int x0=lo(x,w),x1=hi(x,w),y0=lo(y,h),y1=hi(y,h);
    if(x1<x0||y1<y0)return;
    double ax=x[1]-x[0],ay=y[1]-y[0],bx=x[2]-x[0],by=y[2]-y[0],det=ax*by-ay*bx;
    if(std::abs(det)<1e-9)return;
    auto cost=uint64_t(x1-x0+1)*(y1-y0+1);if(cost>budget){budget=0;return;}budget-=cost;
    for(int py=y0;py<=y1;++py)for(int px=x0;px<=x1;++px){
        double u=((px-x[0])*by-(py-y[0])*bx)/det,v=(ax*(py-y[0])-ay*(px-x[0]))/det;
        if(u>=0&&v>=0&&u+v<=1)witness(std::size_t(py)*w+px,float(z[0]+u*(z[1]-z[0])+v*(z[2]-z[0])));
    }
}
}
