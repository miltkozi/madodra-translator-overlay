#pragma once
#include "hud_geometry.h"
#include "portable/simd.h"

namespace md {
// Horizontal brightness profile mirrored around the two center pixels.
// Both halves have exactly radius columns. Round the probe distances
// independently, just as the ornament detector does.
class PlateProjection {
    int radius;
    std::vector<uint16_t> peaks;
public:
    PlateProjection()=default;
    PlateProjection(const Frame& frame,Rect view,int cy){measure(frame,view,cy);}
    void measure(const Frame& frame,Rect view,int cy){
        auto dx=[&](int n){return scaledInt(n,view.w,3840);};
        radius=std::max(dx(1000),dx(880)+dx(115)+1)+2;
        peaks.assign(2*radius,0);
        int mid=view.x+view.w/2;
        int height=scaledInt(30,view.h,2160);
        int left=mid-radius;
        require(left>=view.x && mid+radius<=view.right() && cy-height>=view.y &&
                cy+height<view.bottom(),"Invalid plate projection");
        for(int y=cy-height;y<=cy+height;++y){
            auto row=frame.pixels().data()+size_t(y)*frame.w+left;
            simd::project(row,peaks);
        }
        // Integer division by a positive constant preserves the ordering.
        for(auto& value:peaks)value/=10;
    }

    int peak(int sign,int distance)const{
        // Clamp before mirroring so even the negative-side subtraction
        // cannot overflow or address the column before the buffer.
        int d=std::clamp(distance,-radius,radius-1);
        return peaks.at(sign>0?radius+d:radius-1-d);
    }
};
}
