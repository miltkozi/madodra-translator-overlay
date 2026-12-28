#pragma once
#include "core.h"

namespace md {
inline constexpr bool supportedView(int width,int height){return width>=320 && height>=180;}
inline constexpr double cinemaShift = .061, cinemaSampleY = .911;
inline constexpr Roi narrationBand{.14,.26,.72,.48};
inline constexpr Roi movieBand{.14,.75,.72,.15};
Config storyLayout(const Config&,const Frame&,Rect);
void splitResultLabels(const Frame&,Rect,Blocks&);
inline constexpr Roi pickupBand{.044,.103,.238,.224};
inline constexpr Roi pathBubble{.33,.632,.405,.086};
inline constexpr Roi stoneBand{0,.088,.28,.10};
inline constexpr Roi bannerHeading{.59,.145,.27,.105};
inline constexpr Roi bannerBody{.55,.26,.35,.155};
inline constexpr Roi bannerCards{.40,.835,.38,.08};
inline constexpr int guideStart = 935, dialogueLimit = 938, guideInkTop = 951, guideInkEnd = 993; // per mille

inline bool guideRow(Rect r, Rect v) {
    return r.y >= v.y + v.h * guideStart / 1000 && r.y < v.bottom();
}

inline Rect bubbleGuide(Rect v) {
    int top = v.y + v.h * guideStart / 1000;
    return {v.x + v.w / 2, top, v.w - v.w / 2, v.bottom() - top};
}

// Native coordinates for the keyboard HUD scale independently of the OCR model.
inline Rect hudBox(Rect view,int x,int y,int right,int bottom) {
    return Roi{x/3840.,y/2160.,(right-x)/3840.,(bottom-y)/2160.}.pixels(view);
}
inline constexpr std::array<Roi, 2> skillAreas{{{.28, .12, .44, .12}, {.60, .78, .38, .14}}};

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
inline TextStyle captionStyle(const Block& b,const Frame& f,Rect v,const Config& cfg,bool banner=false){
    if(b.kind==0)return TextStyle::Speaker;
    if(b.singleLine)return TextStyle::SingleLine;
    if(b.kind==1){
        if(cfg.subtitles || b.narration || f.cinema(v))return TextStyle::Centered;
        return TextStyle::Dialogue;
    }
    if(b.leading)return TextStyle::Leading;
    return b.kind==4 || (!banner && b.lines.size()>1)?TextStyle::Leading:TextStyle::Ui;
}
inline bool actionBanner(Rect r,Rect view) {
    return inside(r,hudBox(view,2900,1240,3800,1540)) && r.h<=view.h/16;
}
inline bool bookCaption(std::wstring_view text) {
    return text.starts_with(L"もう何も恐くない") || text.starts_with(L"記憶の光（") ||
           text.starts_with(L"記憶の光(");
}
// Apply the same bounds to the detected ink, its erasure mask and text.
inline Rect safeCaption(Rect r, int kind, Rect view, bool reward) {
    int center = view.x + view.w/2;
    if (kind == 0 && std::abs(r.x + r.w/2 - center) <= view.w/24) {
        int half = std::min(center-r.x,r.right()-center);
        if (half > 0) { r.x = center-half; r.w = 2*half; }
    }
    if (kind == 3 && reward && inside(r, stoneBand.pixels(view))) {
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

inline bool coloredInk(UINT32 p){
    int r=p>>16&255,g=p>>8&255,b=p&255;
    int peak=std::max({r,g,b});
    return peak>150 && peak-std::min({r,g,b})>60;
}
inline int luminance(UINT32 pixel) {
    return int((pixel >> 16 & 255) * 3 + (pixel >> 8 & 255) * 6 + (pixel & 255)) / 10;
}
}
