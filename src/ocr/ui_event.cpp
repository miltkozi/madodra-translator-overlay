#include "ui_grouping_internal.h"
#include "madodra_text_rules.h"

namespace md::ui_detail {
void skillCardRows(Rect v,Blocks& rows){
    auto header=hudBox(v,1980,350,3750,638);
    auto body=hud::skillBody.pixels(v);
    Blocks result;
    Block paragraph{BlockKind::Ui,{},{},{}};
    std::ranges::sort(rows,{},[](auto& b){return b.box.y;});
    for(auto& row:rows){
        if(inside(row.box,header)){
            if(!japanese(row.ja))continue; // Keep separate native Lv and SP numbers.
            row.clipped=row.singleLine=true;
            result.push_back(std::move(row));
        }else if(inside(row.box,body) && row.box.bottom()<=body.bottom()+v.h/180 && row.box.h>=v.h/54){
            if(row.ja.contains(L"ブレイク") && row.ja.contains(L"削減")){
                row.singleLine=row.clipped=true;
                result.push_back(std::move(row));
                continue;
            }
            if(!japanese(row.ja))continue;
            if(!paragraph.ja.empty())paragraph.ja+=L'\n';
            paragraph.ja+=row.ja;
            paragraph.lines.push_back(row.box);
            paragraph.box=paragraph.box.w?united(paragraph.box,row.box):row.box;
            paragraph.ruby.append_range(row.ruby);
        }
    }
    if(paragraph.box.w){paragraph.clipped=true;result.push_back(std::move(paragraph));}
    rows=std::move(result);
}

static bool returnHeader(std::wstring_view text){
    return textRules::matches(text,textRules::returnHeaders);
}
void headerArrowCaption(const Frame& f,Block& b,Rect view){
    if(b.box.y>=view.y+view.h*8/100 || b.box.bottom()>view.y+view.h*10/100)return;
    if(b.box.x>view.x+view.w*8/100 || !supportedView(view.w,view.h))return;
    int rule=verticalRule(f,hud::returnDivider.pixels(view),std::clamp(view.w/110,3,9),72);
    // At small scales the four-pixel rule can straddle two samples.
    // Require the arrow's bright lower arm and dark hollow before using
    // its layout, and only for a page known to carry a return control.
    auto name=std::wstring_view(b.ja);
    if(view.w<960 && (returnHeader(name) || (!name.empty() && returnHeader(name.substr(1))))){
        auto patch=hud::returnArm.pixels(view);
        int peak=0;
        for(int y=patch.y;y<patch.bottom();++y){
            int sum=0;
            for(int x=patch.x;x<patch.right();++x)sum+=luminance(f.pixels()[size_t(y)*f.w+x]);
            peak=std::max(peak,sum/patch.w);
        }
        int hollow=luminance(f.pixels()[size_t(view.y+scaledInt(hud::returnHollow.y,view.h,2160))*f.w+view.x+scaledInt(hud::returnHollow.x,view.w,3840)]);
        if(peak>hollow+32)rule=view.x+scaledInt(hud::returnRule,view.w,3840);
    }
    int divider=rule?rule+scaledInt(hud::returnPadding,view.w,3840):b.box.x;
    int arrowEnd=view.x+scaledInt(hud::arrowEnd,view.w,3840); // 5.0%
    // A clean box can still feather left across the rule on a light page.
    if(b.box.x>divider+view.w/80 || b.box.right()<=divider+view.w/64)return;
    if(b.box.x<arrowEnd && b.ja.size()>=3 && textRules::arrowNoise.contains(b.ja.front())){
        auto rest=b.ja.substr(1);
        if(!knownUiTerm(b.ja) && (knownUiTerm(rest) || returnHeader(rest))){
            b.ja=std::move(rest);
            b.clipped=true;
        }
    }
    if(!rule)return;
    inset(b,divider);
    b.clipped=true;
}

void cardCaptions(Block& b,Rect v,bool unions,bool raid){
    auto fit=[&](int height){
        b.lines={b.box};
        b.clipped=b.singleLine=true;
        b.inkHeight=scaledInt(height,v.h,2160);
    };
    if(unions && inside(b.box,hud::unionCards.pixels(v))){
        // The portrait level and crossed swords are native. The two
        // power labels start in the same column, even on a scrolling list.
        if(b.ja.ends_with(textRules::masterPower) || b.ja.ends_with(textRules::unionPower)){
            b.ja=b.ja.ends_with(textRules::masterPower)?textRules::masterPower:textRules::unionPower;
            inset(b,v.x+scaledInt(hud::unionLabel,v.w,3840));
            fit(50);
        }else if(b.box.x<v.x+v.w*35/100 && japanese(b.ja)){
            fit(50);
            b.leading=true;
        }
    }
    if(!raid || !inside(b.box,hud::raidCard.pixels(v)))return;
    if(b.ja.starts_with(textRules::achievement) || b.ja.starts_with(textRules::achievementNoise)){
        // The much larger gold percentage shares the baseline. Its top
        // and right edges are not part of the small adjacent label.
        b.ja=textRules::achievement;
        b.box=hud::raidRate.pixels(v);
        fit(50);
    }else if(b.ja==textRules::raidEvent)fit(82);
    else if(b.ja.starts_with(textRules::remaining))fit(48);
}

void eventBonus(Block& b,Rect view){
    // The E/up-arrow can be read as E, 回, or omitted from the text
    // while still being covered by the OCR rectangle.
    bool icon=textRules::bonusIcon(b.ja);
    if(!icon && !b.ja.starts_with(textRules::bonus))return;
    int left=0;
    if(inside(b.box,hud::leftIcon.pixels(view)))left=hud::bonusLeft;
    if(inside(b.box,hud::footerIcons.pixels(view))){
        for(int x:hud::bonusColumns){
            int start=view.x+scaledInt(x,view.w,3840);
            if(abs(b.box.x-start)<=scaledInt(hud::bonusTolerance,view.w,3840)){left=x;break;}
        }
    }
    if(!left)return;
    if(icon)b.ja.erase(0,1);
    if(b.ja.size()>4 && b.ja.ends_with(L'%') && iswdigit(b.ja[4]))b.ja.insert(4,L" ");
    inset(b,view.x+scaledInt(left,view.w,3840));
    b.clipped=true;
}

// The Batch Skip list scrolls vertically. Keep each detected baseline, but
// confine the columns to the space between the rules and element badges.
void batchSkipCaptions(Rect v,bool close,Blocks& rows){
    if(!supportedView(v.w,v.h))return;
    auto hasLabel=[&](Rect area){
        return std::ranges::any_of(rows,[&](const Block& b){
            return b.ja==L"まとめてスキップ" && inside(b.box,area);
        });
    };
    // The X can disappear at small scales. The matching title and action
    // button still identify the menu independently of the list contents.
    if(!hasLabel(hudBox(v,1980,1790,2800,2000)))return;
    if(!close && !hasLabel(hudBox(v,0,0,1000,180)))return;
    auto list=hudBox(v,820,460,3000,1780);
    for(auto& b:rows){
        if(b.ja.starts_with(L"※対象コンテンツ"))b.clipped=b.singleLine=true;
        if(!inside(b.box,list))continue;
        auto fit=[&](int left,int right,int height){
            auto cell=hudBox(v,left,0,right,height);
            if(!inside(b.box,{cell.x,v.y,cell.w,v.h}))return;
            auto& r=b.box;
            int h=std::min(r.h,cell.h);
            int x=std::max(r.x,cell.x);
            r={x,r.y+(r.h-h)/2,std::min(r.right(),cell.right())-x,h};
            b.lines={r};
            b.ruby.clear(); // The dotted separator can be detected as a reading.
            b.clipped=b.singleLine=true;
        };
        if(b.ja==L"実行回数" || b.ja==L"消費")fit(2090,2340,70);
        else if(b.ja.starts_with(L"バトル"))fit(1768,2050,80);
        else if(b.ja==L"魔力解放強化")fit(1070,1482,80);
        else if(inside(b.box,hudBox(v,1100,460,1720,1780)))b.clipped=true;
    }
}

void stripTowerDiagram(Rect view,Rect panel,Blocks& lines){
    const auto picture=hudBox(view,880,310,2990,1200);
    const auto body=hudBox(view,660,1380,3180,1810);
    bool caption=false,diagram=false;
    for(const auto& b:lines)if(inside(b.box,panel)){
        caption|=inside(b.box,body) && b.box.w>panel.w/3;
        diagram|=inside(b.box,picture) && b.ja.contains(L"鏡層");
    }
    if(caption && diagram)std::erase_if(lines,[&](const Block& b){
        return inside(b.box,picture) && (b.ja.contains(L"鏡層") || b.ja==L"初回報酬" || b.ja==L"挑戦");
    });
}

// The small ょ just before a line break can be outside the detector's
// last box. Confirm one detached glyph before extending that line's mask.
void recoverTowerKana(const Frame& f,Rect panel,Block& paragraph){
    auto& line=paragraph.lines.back();
    if(!paragraph.ja.ends_with(L"まし") || !inside(line,panel) ||
       line.w<panel.w/2 || line.h<10 || line.h>panel.h/10)return;
    const int left=line.right(),right=std::min(panel.right(),left+line.h);
    if(right<=left || line.y<panel.y || line.bottom()>panel.bottom())return;
    int first=right,last=left,count=0;
    for(int y=line.y+line.h/6;y<line.bottom()-line.h/8;++y){
        auto row=f.pixels().data()+size_t(y)*f.w;
        for(int x=left;x<right;++x)if(luminance(row[x])>=180){
            first=std::min(first,x);last=std::max(last,x);++count;
        }
    }
    if(count<line.h*line.h/50 || first-left>line.h/3 ||
       last-first<line.h/6 || last-first>line.h*2/3 || last>=right-1)return;
    line.w=std::min(right,last+1+std::max(2,line.h/12))-line.x;
    paragraph.box=united(paragraph.box,line);
    paragraph.ja+=L'ょ';
}
}

namespace md {
// The disabled layer card is visible underneath the tower drawer. A
// detector can span its heading and the first-reward label in one box.
void recoverTower(const Frame& f,Rect v,Blocks& rows,const ReadRegion& read){
    if(foreground(f,v).bounds.w)return;
    const auto inactive=hudBox(v,505,295,1950,820);
    const auto area=hudBox(v,1970,256,3780,1800);
    const auto seam=hudBox(v,1500,280,2310,1130);
    auto floor=[&](const Block& b){return inside(b.box,inactive) && b.ja.contains(L"鏡層");};
    auto merged=[&](const Block& b){
        return inside(b.box,seam) && b.box.x<area.x && b.box.right()>area.x &&
               (b.ja.contains(L"鏡層") || b.ja.contains(L"初回報酬"));
    };
    bool tower=false,details=false,reward=false;
    for(const auto& b:rows){
        tower|=floor(b) || (b.ja==L"タワー" && inside(b.box,hudBox(v,0,0,1600,260)));
        if(!inside(b.box,area))continue;
        details|=b.ja.starts_with(L"推奨") || b.ja.starts_with(L"パーティ") || b.ja==L"編成";
        reward|=b.ja==L"初回報酬";
    }
    if(!tower || !details)return;
    if(read && std::ranges::any_of(rows,merged)){
        for(auto& row:read(f,area))if(inside(row.box,area) && row.ja.contains(L"初回報酬")){
            std::erase_if(rows,[&](auto& b){return merged(b) && abs(b.box.y-row.box.y)<v.h/16;});
            if(!reward)rows.push_back(std::move(row));
            reward=true;
            break;
        }
    }
    if(reward)std::erase_if(rows,[&](const Block& b){return floor(b) && b.box.right()<=area.x;});
}
}
