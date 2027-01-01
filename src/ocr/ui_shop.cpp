#include "ui_grouping_internal.h"
#include "madodra_text_rules.h"

namespace md {
bool remainingCount(std::wstring_view text){return textRules::remainingCount(text);}

namespace ui_detail {
// Anchor only paired rows on the settled Exchange grid. During a scroll
// the detected text must keep its actual position for retirement tracking.
static int productHalfWidth(const Frame& f,Rect view,int x,int y){
    // Use the outermost bright, neutral strokes rather than the number
    // of characters the recognizer happened to return.
    auto r=hudBox(view,x-320,y-35,x+320,y+35);
    int extent=0;
    for(int i=r.x;i<r.right();++i){
        int hits=0;
        for(int j=r.y;j<r.bottom();++j){
            auto p=f.pixels()[size_t(j)*f.w+i];
            int red=(p>>16)&255,green=(p>>8)&255,blue=p&255;
            hits+=std::min({red,green,blue})>175 && std::max({red,green,blue})-std::min({red,green,blue})<60;
        }
        if(hits>=std::max(1,r.h/16))extent=std::max(extent,abs(i-(r.x+r.w/2)));
    }
    // Round up to a stable width across compression and mascot glows.
    int reach=scaledInt(extent,3840,view.w);
    return std::clamp(((reach+31)/32)*32+20,128,320);
}

void alignExchangeRows(const Frame& f,Rect view,Blocks& lines){
    auto has=[&](const Str& text){return std::ranges::find(lines,text,&Block::ja)!=lines.end();};
    if(!has(textRules::exchange) || !has(textRules::bulkExchange))return;
    for(int x:hud::productColumns)for(int y:hud::productRows){
        auto nameBand=hudBox(view,x-105,y-16,x+105,y+16);
        auto countBand=hudBox(view,x-48,y+108,x+48,y+140);
        auto name=std::ranges::find_if(lines,[&](const Block& row){
            return inside(row.box,nameBand) && row.box.w<view.w/5 && japanese(row.ja) && !remainingCount(row.ja);
        });
        auto count=std::ranges::find_if(lines,[&](const Block& row){
            return inside(row.box,countBand) && remainingCount(row.ja);
        });
        if(name==lines.end() || count==lines.end())continue;
        auto place=[](Block& b,Rect r){
            b.box=r;
            b.lines={r};
            b.singleLine=b.clipped=true;
        };
        // Bound the mask by the printed product and the dark quantity rail.
        int half=productHalfWidth(f,view,x,y);
        place(*name,hudBox(view,x-half,y-42,x+half,y+42));
        std::erase(count->ja,L' ');
        std::erase(count->ja,L'　');
        place(*count,hudBox(view,x-180,y+93,x+180,y+155));
    }
}

static void joinBannerHeading(Rect view,Blocks& lines){
    auto heading=bannerHeading.pixels(view);
    for(auto& first:lines){
        if(!inside(first.box,heading) || !(first.ja.ends_with(textRules::featureHead) || first.ja.ends_with(textRules::shortFeatureHead)))continue;
        for(auto& second:lines){
            if(!inside(second.box,heading) || !second.ja.starts_with(textRules::featureTail) ||
               second.box.y<=first.box.y || second.box.y>first.box.bottom()+first.box.h/2)continue;
            if(first.ja.ends_with(textRules::shortFeatureHead))first.ja+=L'ー';
            first.ja+=second.ja;
            first.lines={first.box,second.box};
            first.ruby.append_range(second.ruby);
            first.box=united(first.box,second.box);
            first.clipped=true;
            second.ja.clear();
            break;
        }
    }
}

// The translucent banner can fuse adjacent detection rows. Lay out the
// whole description together while retaining its per-line erasure masks.
void assembleGachaBanner(Rect view,bool touchGacha,Blocks& lines){
    joinBannerHeading(view,lines);
    auto band=touchGacha?Roi{.55,.26,.38,.20}.pixels(view):bannerBody.pixels(view);
    Block description{BlockKind::Ui,{},L"",L""};
    for(auto& row:lines){
        // A lone kanji in the PU badge fails the ordinary UI-language
        // filter. Keep it independent of the description and its mask.
        if(textRules::pickupRate(row.ja) &&
           inside(row.box,hud::questPower.pixels(view))){
            row.ko=textRules::pickupKo+row.ja.substr(3);
            row.clipped=row.singleLine=true;
            continue;
        }
        if(!row.ko.empty() || !japanese(row.ja) || !inside(row.box,band))continue;
        // A bright promo can obscure the beginning of this centered
        // line. Reflect the right edge to cover the missing prefix.
        if(row.ja.starts_with(textRules::bonusTail)){
            int left=2*(view.x+scaledInt(hud::bannerCenter,view.w,1920))-row.box.right();
            if(left<row.box.x && left>=band.x){
                row.box.w+=row.box.x-left;
                row.box.x=left;
                row.ja=textRules::bonusPrefix+row.ja;
            }
        }
        if(!description.ja.empty() && scalarCount(row.ja)>3)description.ja+=L'\n';
        description.ja+=row.ja;
        int bottom=std::min(band.bottom(),row.box.bottom());
        row.box.y=std::max(band.y,row.box.y);
        row.box.h=bottom-row.box.y;
        int right=std::min(band.right(),row.box.right());
        row.box.x=std::max(band.x,row.box.x);
        row.box.w=right-row.box.x;
        description.lines.push_back(row.box);
        description.ruby.append_range(row.ruby);
        description.box=description.box.w?united(description.box,row.box):row.box;
        row.ja.clear();
    }
    if(description.box.w){
        description.clipped=true;
        lines.push_back(std::move(description));
    }
}
}
}
