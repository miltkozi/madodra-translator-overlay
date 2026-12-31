#pragma once
#include "frame.h"
#include "madodra_layout.h"
#include "block.h"
#include "config.h"
#include <concepts>

namespace md {
inline constexpr bool supportedView(int width,int height){return width>=320 && height>=180;}
bool letterboxMovie(const Frame&,Rect,bool allowHybridMask=true);
bool touchStory(const Frame&,Rect,bool keyboard=true);
Rect storyBaselineInk(const Frame&,Rect band);
bool homeSpeechVisible(const Frame&,Rect);
Rect mobileSubtitlePill(const Frame&,Rect,bool keyboard=true);
LayoutConfig storyLayout(const LayoutConfig&,const Frame&,Rect);
// Keep the caller's recognition and presentation settings around the adjusted regions.
template<class T> requires std::derived_from<T,LayoutConfig>
T storyLayout(const T& cfg,const Frame& frame,Rect view){
    auto result=cfg;
    static_cast<LayoutConfig&>(result)=storyLayout(static_cast<const LayoutConfig&>(cfg),frame,view);
    return result;
}
void splitResultLabels(const Frame&,Rect,Blocks&);

inline bool guideRow(Rect r, Rect v) {
    return r.y >= v.y + v.h * guideStart / 1000 && r.y < v.bottom();
}

inline Rect bubbleGuide(Rect v) {
    int top = v.y + v.h * guideStart / 1000;
    return {v.x + v.w / 2, top, v.w - v.w / 2, v.bottom() - top};
}

inline Rect centeredView(Rect v){
    int w=std::min(v.w,scaledInt(1920,v.h,1080));
    return {v.x+(v.w-w)/2,v.y,w,v.h};
}
// Result artwork stays centered on the physical display. Move it only
// when an inset would obscure the fitted 16:9 content on that axis.
inline Rect resultView(const Frame& f,Rect safe){
    int w=std::min(safe.w,scaledInt(1920,safe.h,1080));
    int h=std::min(safe.h,scaledInt(1080,safe.w,1920));
    return {std::clamp((f.w-w)/2,safe.x,safe.right()-w),
            std::clamp((f.h-h)/2,safe.y,safe.bottom()-h),w,h};
}
// The playfield extends sideways. Menus, portraits and commands keep their
// height scale, with the outer controls inset from each safe edge.
struct BattleViews {
    Rect left,center,right;
    bool wide;
    explicit BattleViews(Rect v,int frameWidth=0):left(centeredView(v)),center(left),right(left),wide(v.w-center.w>v.h/32){
        if(!wide)return;
        if(!frameWidth)frameWidth=v.right()+v.x;
        // The cutout consumes only its own side's touch margin.
        center.x=std::clamp((frameWidth-center.w)/2,v.x,v.right()-center.w);
        const int margin=scaledInt(hud::touchMargin,v.h,1080);
        left.x=std::clamp(margin,v.x,center.x);
        right.x=std::clamp(frameWidth-margin-right.w,center.x,v.right()-right.w);
        right.y+=scaledInt(hud::touchDrop,v.h,1080);
    }
};

// Native coordinates for the keyboard HUD scale independently of the OCR model.
inline Rect hudBox(Rect view,int x,int y,int right,int bottom) {
    return Roi{x/3840.,y/2160.,(right-x)/3840.,(bottom-y)/2160.}.pixels(view);
}

inline bool inside(Rect box, Rect bounds) {
    auto x = box.x + box.w / 2, y = box.y + box.h / 2;
    return x >= bounds.x && x < bounds.right() && y >= bounds.y && y < bounds.bottom();
}

Rect speakerCaption(const Frame&,Rect,Rect,std::wstring_view);
inline Rect speakerCrop(const Frame& f,Rect view,Rect band){
    if(auto plate=f.plateInterior(view,band);plate.w)return plate;
    // Subpixel ornaments may vanish entirely. Cover up to eighteen
    // full-width glyphs without shifting a customized off-center ROI.
    if(view.h<540 && abs(band.x+band.w/2-view.x-view.w/2)<view.w/40 && band.w<view.w*2/5)
        return {view.x+view.w/2-view.w/5,band.y,2*(view.w/5),band.h};
    return band;
}
inline bool actionBanner(Rect r,Rect view) {
    return inside(r,hud::actionBanner.pixels(view)) && r.h<=view.h/16;
}
// Apply the same bounds to the detected ink, its erasure mask and text.
inline Rect safeCaption(Rect r, BlockKind kind, Rect view, bool reward) {
    int center = view.x + view.w/2;
    if (kind == BlockKind::Speaker && std::abs(r.x + r.w/2 - center) <= view.w/24) {
        int half = std::min(center-r.x,r.right()-center);
        if (half > 0) { r.x = center-half; r.w = 2*half; }
    }
    if (kind == BlockKind::Ui && reward && inside(r, stoneBand.pixels(view))) {
        int left = std::max(r.x, view.x+(view.w*43+999)/1000);
        r.w = std::max(0,r.right()-left);
        r.x = left;
    }
    return r;
}

inline Rect united(Rect a, Rect b) {
    int x = std::min(a.x, b.x), y = std::min(a.y, b.y);
    return {x, y, std::max(a.right(), b.right()) - x, std::max(a.bottom(), b.bottom()) - y};
}

inline bool coloredInk(uint32_t p){
    int r=p>>16&255,g=p>>8&255,b=p&255;
    int peak=std::max({r,g,b});
    return peak>150 && peak-std::min({r,g,b})>60;
}
inline int luminance(uint32_t pixel) {
    return int((pixel >> 16 & 255) * 3 + (pixel >> 8 & 255) * 6 + (pixel & 255)) / 10;
}
}
