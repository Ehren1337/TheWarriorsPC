#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace temp_recomp {
struct ClipRectangle { int32_t left,top,right,bottom; };
// At most 17 horizontal bands, each with at most nine uncovered intervals.
// Storage is bounded scratch, not an image allocation. Common paths write one
// rectangle only; the unused array elements are deliberately not initialized.
struct ScissorCoverage {
    std::array<ClipRectangle,153> regions;
    uint32_t count=0;
    bool Contains(int32_t x,int32_t y)const {
        for(unsigned n=0;n<count;++n){const auto&r=regions[n];if(x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom)return true;}
        return false;
    }
};
inline bool Nonempty(ClipRectangle r){return r.left<r.right&&r.top<r.bottom;}
inline ClipRectangle IntersectClip(ClipRectangle a,ClipRectangle b){
    return {std::max(a.left,b.left),std::max(a.top,b.top),std::min(a.right,b.right),std::min(a.bottom,b.bottom)};
}
// For finite coordinates and target dimensions representable as int32_t,
// clamping before truncation gives the same integer edges.
inline ClipRectangle ScaleAndClampClip(float scale, float width, float height,
                                       float left, float top, float right, float bottom) {
    const auto clip = [scale](float value, float extent) {
        return int32_t(std::min(std::max(value * scale, 0.0f), extent));
    };
    return {clip(left, width), clip(top, height), clip(right, width), clip(bottom, height)};
}
inline void PlanScissorCoverage(ClipRectangle bounds,std::span<const ClipRectangle>input,bool exclusive,ScissorCoverage&out){
    if(input.size()>8)throw std::invalid_argument("Native scissor count exceeds eight regions");
    out.count=0;if(!Nonempty(bounds))return;
    if(input.empty()){out.regions[out.count++]=bounds;return;}
    if(input.size()==1&&!exclusive){auto r=IntersectClip(bounds,input.front());if(Nonempty(r))out.regions[out.count++]=r;return;}
    std::array<ClipRectangle,8>clipped;unsigned used=0;
    std::array<int32_t,18>ys;unsigned ycount=0;ys[ycount++]=bounds.top;ys[ycount++]=bounds.bottom;
    for(auto r:input){r=IntersectClip(bounds,r);if(!Nonempty(r))continue;clipped[used++]=r;ys[ycount++]=r.top;ys[ycount++]=r.bottom;}
    if(!used){if(exclusive)out.regions[out.count++]=bounds;return;}
    std::sort(ys.begin(),ys.begin()+ycount);ycount=unsigned(std::unique(ys.begin(),ys.begin()+ycount)-ys.begin());
    for(unsigned band=1;band<ycount;++band){
        const int32_t top=ys[band-1],bottom=ys[band];
        std::array<std::pair<int32_t,int32_t>,8>intervals;unsigned count=0;
        for(unsigned n=0;n<used;++n){auto r=clipped[n];if(r.top<=top&&r.bottom>=bottom)intervals[count++]={r.left,r.right};}
        std::sort(intervals.begin(),intervals.begin()+count);
        auto append=[&](int32_t left,int32_t right){
            if(left>=right)return;
            // Adjacent bands with the same interval can share a single draw.
            for(unsigned n=out.count;n;--n){auto&r=out.regions[n-1];if(r.bottom==top&&r.left==left&&r.right==right){r.bottom=bottom;return;}}
            if(out.count==out.regions.size())throw std::logic_error("Native scissor coverage bound violated");
            out.regions[out.count++]={left,top,right,bottom};
        };
        int32_t cursor=bounds.left;unsigned i=0;
        while(i<count){auto [left,right]=intervals[i++];while(i<count&&intervals[i].first<=right)right=std::max(right,intervals[i++].second);
            if(exclusive){append(cursor,left);cursor=right;}else append(left,right);
        }
        if(exclusive)append(cursor,bounds.right);
    }
}
}
