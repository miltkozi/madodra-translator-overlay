#include "frame.h"
#include "config.h"
#include "hud_geometry.h"
#include "portable/simd.h"
#include <bit>
#include <cstring>

namespace md {
void validateSize(int w,int h){
    require(w>0 && h>0 && w<=16384 && h<=16384 && int64_t(w)*h<=67000000,"Invalid frame size");
}
OwnedFrame::OwnedFrame(int width,int height){
    w=width;h=height;
    validateSize(w,h);
    data.resize(size_t(w)*h);
}

OwnedFrame Frame::clone()const{
    OwnedFrame result;
    result.w=w;result.h=h;result.content=content;result.hybridSubtitleMask=hybridSubtitleMask;
    const auto source=pixels();
    result.data.assign(source.begin(),source.end());
    return result;
}
OwnedFrame FrameView::copy(std::optional<Rect> crop)const{
    OwnedFrame result;
    copyInto(result,crop);
    return result;
}
void FrameView::copyInto(OwnedFrame& result,std::optional<Rect> crop)const{
    validateSize(width,height);
    const Rect r=crop.value_or(Rect{0,0,width,height});
    require(r.x>=0 && r.y>=0 && r.w>0 && r.h>0 && r.x<=width-r.w && r.y<=height-r.h,"Invalid crop");
    // Last row need not contain padding. Check before multiplying untrusted strides.
    require(pixelStride>=4 && rowStride>=4 && size_t(width-1)<=(rowStride-4)/pixelStride,"Invalid pixel stride");
    const auto used=size_t(width-1)*pixelStride+4;
    require(used<=bytes.size() && size_t(height-1)<=(bytes.size()-used)/rowStride,"Incomplete image plane");
    // A self-crop can invalidate its input on resize, even before the first row copy.
    if(!result.data.empty()){
        const auto before=std::less<const void*>{};
        require(!before(bytes.data(),result.data.data()+result.data.size()) ||
                !before(result.data.data(),bytes.data()+bytes.size()),"Overlapping frame storage");
    }
    result.data.resize(size_t(r.w)*r.h);
    result.w=r.w;result.h=r.h;
    result.content={};result.hybridSubtitleMask={};
    const int red=format==PixelFormat::RGBA8888?0:2;
    for(int y=0;y<r.h;++y){
        auto row=bytes.data()+size_t(r.y+y)*rowStride+size_t(r.x)*pixelStride;
        auto dst=result.data.data()+size_t(y)*r.w;
        int x=0;
        if(pixelStride==4 && std::endian::native==std::endian::little){
            if(format==PixelFormat::PBGRA8888){
                std::memcpy(dst,row,size_t(r.w)*4);
                continue;
            }
            x=simd::premultiply(row,dst,r.w,red==0);
        }
        for(;x<r.w;++x){
            auto p=row+size_t(x)*pixelStride;
            const uint32_t a=p[3];
            auto channel=[&](uint32_t c){return a==255 || format==PixelFormat::PBGRA8888?c:(a*c+127)/255;};
            dst[x]=(a<<24)|(channel(p[red])<<16)|(channel(p[1])<<8)|channel(p[2-red]);
        }
    }
}

Rect viewport(int w,int h,Insets i,double aspect){
    require(i.left>=0 && i.top>=0 && i.right>=0 && i.bottom>=0 &&
            int64_t(i.left)+i.right<w && int64_t(i.top)+i.bottom<h &&
            std::isfinite(aspect) && aspect>=0,"Invalid viewport");
    w-=i.left+i.right;
    h-=i.top+i.bottom;
    if(!aspect)return {i.left,i.top,w,h};
    const int a=int(std::min(double(w),std::round(h*aspect)));
    const int b=int(std::min(double(h),std::round(w/aspect)));
    require(a && b,"Empty viewport");
    return {i.left+(w-a)/2,i.top+(h-b)/2,a,b};
}
Rect Roi::pixels(Rect r)const{
    int l=int(std::round(x*r.w)),t=int(std::round(y*r.h));
    Rect result{r.x+l,r.y+t,int(std::round((x+w)*r.w))-l,int(std::round((y+h)*r.h))-t};
    require(result.w>0 && result.h>0 && l>=0 && t>=0 && result.right()<=r.right() && result.bottom()<=r.bottom(),"ROI outside image or smaller than a pixel");
    return result;
}
Roi Roi::ratio(Rect b,Rect v){return {double(b.x-v.x)/v.w,double(b.y-v.y)/v.h,double(b.w)/v.w,double(b.h)/v.h};}
LayoutConfig LayoutConfig::layout(bool letterbox,bool film)const{
    LayoutConfig c=*this;
    if(cinematic && film){
        c.subtitles=true;c.choices=false;c.episode=false;
        c.regions[1]={.14,.839,.72,.11};
    }else if(cinematic && letterbox){
        for(int i=0;i<2;++i)c.regions[i].y=std::max(0.,regions[i].y-cinemaShift);
    }
    return c;
}
}
