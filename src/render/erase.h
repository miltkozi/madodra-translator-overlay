#pragma once
#include "madodra_text_rules.h"
#include "scene_router.h"
#include "config.h"

namespace md {
struct CaptionInk {
    uint32_t color=0xfff6f7fb;
    int span=0,margin=INT_MAX;
};
constexpr bool validInkDensity(int64_t bright,int width,int height) noexcept {
    const auto area=int64_t(width)*height;
    return bright*100>=area && bright*2<=area;
}

struct EraseEnv {
    int strip{};
    bool reward=false;
    Rect speech{};
    unsigned pickups=0;
    Rect view{};
    Rect caption(const Frame& src,const Block& b,Rect r)const{
        return b.kind==BlockKind::Speaker?speakerCaption(src,view,r,b.ja):safeCaption(r,b.kind,view,reward);
    }
    bool darkPickup(Rect r)const{
        if(!pickups || inside(r,speech) || !inside(r,pickupBand.pixels(view)))return false;
        int y=scaledInt(r.y+r.h/2-view.y,2160,view.h);
        for(int i=0;i<3;++i)if((pickups&(1u<<i)) && abs(y-300-155*i)<77)return true;
        return false;
    }
    bool tight(const Block& b,Rect r)const{
        // The battlefield ultimate caption sits directly beside its hotkey.
        // The quest Skip button moves with the panel just below the
        // crossed swords. Its feather must stay inside the button label.
        return b.kind==BlockKind::Ui && (b.clipped || guideRow(r,view) || b.ja==L"必殺技" || b.battleBanner ||
                             (b.ja==L"スキップ" && inside(r,hud::skipButton.pixels(view))) ||
                             textRules::bookCaption(b.ja) || (inside(r,pickupBand.pixels(view)) && !inside(r,speech)) ||
                             b.ja.ends_with(L"へ向かう") || b.ja==L"キャンセル" ||
                             (reward && inside(r,stoneBand.pixels(view))));
    }
    static bool pickupBadge(const Block& b){
        return b.kind==BlockKind::Ui && b.clipped && b.ja.starts_with(L"PU率") && b.ja.size()>=5;
    }
    Rect dirtyBounds(const Frame& src,const Block& b,const EraseStyle& cfg)const{
        bool guide=tight(b,caption(src,b,b.box)) || b.kind==BlockKind::Speaker;
        Rect result{};
        auto add=[&](Rect r){
            r=caption(src,b,r);
            if(!r.w || !r.h)return;
            // Enclose both possible erase paths, including detached ruby.
            int radius=std::clamp(r.h/12,2,7)+2;
            int dx=guide?0:std::max(radius,std::max(4,int(r.h*(b.kind==BlockKind::Dialogue?.95:.36)))+2);
            int dy=guide?0:std::max(radius,std::clamp(r.h/8,2,9)+2);
            int x=std::max(0,r.x-dx),y=std::max(0,r.y-dy);
            int limit=b.kind==BlockKind::Dialogue && !cfg.subtitles?strip:src.h;
            if(b.eraseBottom)limit=std::min(limit,b.eraseBottom);
            Rect area{x,y,std::min(src.w,r.right()+dx)-x,std::min(limit,r.bottom()+dy)-y};
            if(area.w>0 && area.h>0)result=result.w?united(result,area):area;
        };
        // The rose badge erases the entire box. Its fallback uses the lines.
        if(b.lines.empty() || pickupBadge(b))add(b.box);
        for(auto line:b.lines)add(line);
        if(b.kind==BlockKind::Dialogue || b.kind==BlockKind::Ui)for(auto ruby:b.ruby)add(ruby);
        return result;
    }
};

void releaseReconstructionScratch() noexcept;
EraseEnv makeEraseEnv(const Frame&,Rect);
bool eraseBlock(OwnedFrame&,const Frame&,const Block&,const Blocks&,const EraseStyle&,const EraseEnv&,
                CaptionInk&,const CaptionInk* cached=nullptr,bool fast=false);
}
