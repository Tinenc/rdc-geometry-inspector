#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace rdc {
struct CaptureView {
    uint32_t x, y, w, h;
    bool full(uint32_t sw,uint32_t sh) const {return !x && !y && w==sw && h==sh;}
    bool inside(uint32_t sw,uint32_t sh) const {return w && h && x<=sw && y<=sh && w<=sw-x && h<=sh-y;}
    float localX(float rasterX) const {return rasterX-float(x);}
    float localY(float rasterY) const {return rasterY-float(y);}
};

// Only the viewport of the matched main-view depth emit is a presentation
// candidate. An object bounding box, clear pixels, or a scissor alone is not.
inline CaptureView depthView(uint32_t sw,uint32_t sh,double x,double y,double w,double h,
                             bool scissor,int sx,int sy,int sWidth,int sHeight,double rgbW,double rgbH) {
    const CaptureView full{0,0,sw,sh};
    for(double v:{x,y,w,h}) if(!std::isfinite(v)||v<0||v>UINT32_MAX||std::floor(v)!=v)return full;
    CaptureView r{uint32_t(x),uint32_t(y),uint32_t(w),uint32_t(h)};
    if(!r.inside(sw,sh)||r.full(sw,sh))return full;
    if(scissor && (sx>x||sy>y||int64_t(sx)+sWidth<x+w||int64_t(sy)+sHeight<y+h))return full;
    // Don't expand cinematic letterboxing, shadow atlases or split views into RGB.
    // Allow one pixel of rounding in either axis during resolution scaling.
    if(!(rgbW>0 && rgbH>0) || std::abs(w*rgbH-h*rgbW)>std::max(rgbW,rgbH))return full;
    return r;
}

// Packed R32G32_UINT is (triangle key, reverse depth bits). Don't interpret
// the bounds of nonzero pixels as a viewport; a sparse scene keeps its sky.
inline bool otherVisiblePixels(std::span<const uint8_t> bytes,uint32_t sw,uint32_t sh,CaptureView r) {
    if(!r.inside(sw,sh) || uint64_t(sw)*sh>UINT32_MAX || bytes.size()!=size_t(sw)*sh*8)
        throw std::runtime_error("Invalid visibility surface/viewport");
    if(r.full(sw,sh))return false;
    auto used=[&](size_t lo,size_t hi){
        for(size_t i=lo;i<hi;++i){uint32_t key;std::memcpy(&key,bytes.data()+i*8,4);if(key>>7)return true;}
        return false;
    };
    for(uint32_t y=0;y<sh;++y){
        const auto row=size_t(y)*sw;
        if(y<r.y||y-r.y>=r.h){if(used(row,row+sw))return true;}
        else if(used(row,row+r.x)||used(row+r.x+r.w,row+sw))return true;
    }
    return false;
}

inline std::vector<uint8_t> cropVisibility(std::span<const uint8_t> bytes,uint32_t sw,uint32_t sh,CaptureView r) {
    if(!r.inside(sw,sh) || uint64_t(sw)*sh>UINT32_MAX || bytes.size()!=size_t(sw)*sh*8)
        throw std::runtime_error("Invalid visibility crop");
    std::vector<uint8_t> dst(size_t(r.w)*r.h*8);
    for(uint32_t y=0;y<r.h;++y)
        std::memcpy(dst.data()+size_t(y)*r.w*8,bytes.data()+(size_t(y+r.y)*sw+r.x)*8,size_t(r.w)*8);
    return dst;
}
} // namespace rdc
