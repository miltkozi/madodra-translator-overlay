#include "ui_ocr.h"
#include "scene_router.h"
#include "ui_text_detail.h"

namespace md {
Rect missingQuestPartyName(const Frame&,Rect,const Blocks&);
std::wstring_view defaultPartyNumber(std::wstring_view);
namespace {
bool has(const Blocks& rows,std::wstring_view word){
    return std::ranges::any_of(rows,[&](const Block& b){return b.ja.contains(word);});
}

// During the return to Result the outgoing plaque overlaps the book.
// Isolate the bright incoming line and recover the actual episode number.
void recoverBook(const Frame& f,Rect v,Blocks& rows,const ReadRegion& read){
    auto area=hud::bookEpisode.pixels(resultView(f,v));
    auto hit=std::ranges::find_if(rows,[&](const Block& b){
        return inside(b.box,area) && b.ja.contains(L"Episode") && !numberedEpisode(b.ja);
    });
    if(hit==rows.end())return;
    auto panel=foreground(f,v).reward;
    if(panel!=RewardPanel::Limit && panel!=RewardPanel::Result)return;
    OwnedFrame mask(area.w,area.h);
    for(int y=0;y<area.h;++y)for(int x=0;x<area.w;++x){
        auto px=f.pixels()[size_t(area.y+y)*f.w+area.x+x];
        auto value=std::clamp((luminance(px)-150)*5,0,255);
        mask.data[size_t(y)*area.w+x]=0xff000000u|uint32_t(value)*0x010101u;
    }
    for(auto& row:read(mask,mask.rect())){
        repairEpisode(row.ja);
        if(row.confidence<.9f || !numberedEpisode(row.ja) || !japanese(row.ja) ||
           !hit->ja.contains(row.ja.substr(0,3)))continue;
        row.kind=BlockKind::Ui;
        auto restore=[&](Rect& r){r.x+=area.x;r.y+=area.y;};
        restore(row.box);
        for(auto& line:row.lines)restore(line);
        for(auto& ruby:row.ruby)restore(ruby);
        if(row.lines.empty())row.lines={row.box};
        row.clipped=true;
        *hit=std::move(row);
        return;
    }
}

// A textured map under the translucent quest panel can hide the name in
// the downscaled pass. Retry only the empty cell between power and Edit.
void recoverPartyName(const Frame& f,Rect v,Blocks& rows,const ReadRegion& read){
    const auto crop=missingQuestPartyName(f,v,rows);
    if(!crop.w)return;
    for(auto& hit:read(f,crop)){
        if(!inside(hit.box,crop) || hit.box.h<crop.h/3)continue;
        if(!uiLabel(hit.ja) && defaultPartyNumber(hit.ja).empty())continue;
        ui_detail::inset(hit,crop.x);
        hit.lines={hit.box};
        hit.ruby.clear();
        hit.kind=BlockKind::Ui;
        hit.singleLine=hit.clipped=true;
        rows.push_back(std::move(hit));
        break;
    }
}

// The formation dropdown is translucent. Its gold subsection heading
// and the black text of the last visible card share a detection band.
void recoverFormation(const Frame& f,Rect v,Blocks& rows,const ReadRegion& read){
    if(!has(rows,L"編成プリセット") || !has(rows,L"自動編成"))return;
    auto left=hud::formationLeft.pixels(v);
    auto right=hud::formationRight.pixels(v);
    auto crosses=[&](const Block& b){
        return b.box.x<left.right()-v.w/32 && b.box.right()>right.x+v.w/32 &&
               inside(b.box,united(left,right));
    };
    if(!std::ranges::any_of(rows,crosses))return;
    std::erase_if(rows,crosses);
    for(auto area:{left,right}){
        for(auto& row:read(f,area)){
            if(!uiLabel(row.ja) || row.box.h<area.h/4)continue;
            if(std::ranges::any_of(rows,[&](const Block& b){return b.ja==row.ja && inside(b.box,area);}))continue;
            row.kind=BlockKind::Ui;
            row.clipped=true;
            row.singleLine=true;
            rows.push_back(std::move(row));
        }
    }
}

}

// Locate the white cube in its blue hexagon. A one-pixel neighborhood
// compensates for the thin blue border blending into the white center.
std::vector<Rect> barrierSlots(const Frame& f,Rect v){
    if(!supportedView(v.w,v.h))return {};
    auto search=hud::barrierSearch.pixels(v);
    auto dx=[&](int x){return scaledInt(x,v.w,3840);};
    auto dy=[&](int y){return scaledInt(y,v.h,2160);};
    const int sx=std::max(1,dx(4)),sy=std::max(1,dy(4));
    const int side=dx(22),top=dy(20),bottom=dy(15),tip=dy(21),middle=dy(12);
    const int coreX=dx(6),coreY=dy(6),radius=v.h<2160?1:0;
    auto at=[&](int x,int y){return f.pixels()[size_t(y)*f.w+x];};
    auto white=[](uint32_t p){return std::min({p&255,(p>>8)&255,(p>>16)&255})>222;};
    auto blue=[](uint32_t p){
        int r=p>>16&255,g=p>>8&255,b=p&255;
        return b>148 && b-r>55 && b-g>13 && g>94 && g<213;
    };
    auto nearby=[&](int x,int y,auto matches){
        for(int j=y-radius;j<=y+radius;++j)for(int i=x-radius;i<=x+radius;++i)
            if(matches(at(i,j)))return true;
        return false;
    };
    struct Center {
        int x,y,n;
        int cx()const{return (x+n/2)/n;}
        int cy()const{return (y+n/2)/n;}
    };
    std::vector<Center> centers;
    for(int y=search.y;y<search.bottom();y+=sy)for(int x=search.x;x<search.right();x+=sx){
        // The white tip disappears first under area averaging. Require
        // a broad neutral center instead of mistaking blue effects for it.
        if(!white(at(x,y)) || !white(at(x-coreX,y)) || !white(at(x+coreX,y)) ||
           !white(at(x,y-coreY)) || !nearby(x,y-middle,white))continue;
        if(!radius && !white(at(x,y+tip)))continue;
        if(!nearby(x,y-top,blue) || !nearby(x-side,y,blue) || !nearby(x+side,y,blue) ||
           !nearby(x-side,y+bottom,blue) || !nearby(x+side,y+bottom,blue))continue;
        auto hit=std::ranges::find_if(centers,[&](const Center& c){
            return abs(c.cx()-x)<side && abs(c.cy()-y)<top;
        });
        if(hit!=centers.end()){
            if(radius){hit->x+=x;hit->y+=y;++hit->n;}
        }else if(centers.size()<10)centers.push_back({x,y,1});
    }
    std::vector<Rect> slots;
    for(auto& c:centers)slots.push_back({c.cx()+dx(40),c.cy()-dy(36),dx(352),dy(72)});
    return slots;
}

namespace {
// A merged row still owns every original label until all of them have
// been recovered. Never hide a neighbor or publish a duplicate over it.
void replaceBarriers(Blocks& rows,Blocks& recovered){
    constexpr std::wstring_view label=L"バリア付与";
    auto overlaps=[](const Block& a,const Block& b){
        return inside(a.box,b.box) || inside(b.box,a.box);
    };
    for(auto& row:rows){
        if(!row.ja.contains(label))continue;
        int expected=0;
        for(size_t i=0;(i=row.ja.find(label,i))!=Str::npos;i+=label.size())++expected;
        auto same=[&](const Block& hit){return overlaps(row,hit);};
        if(std::ranges::count_if(recovered,same)<expected)std::erase_if(recovered,same);
    }
    std::erase_if(rows,[&](const Block& b){
        return b.ja.contains(label) && std::ranges::any_of(recovered,[&](const Block& hit){return overlaps(b,hit);});
    });
    rows.append_range(recovered);
}

// Fit the visible label and its erase mask together. Keep the original
// OCR crops large enough to read the characters beside the number key.
void protectUltimateKey(Blocks& rows,Rect v,Rect ultimate){
    int cy=ultimate.y+ultimate.h/2,half=scaledInt(40,v.h,2160);
    int keyX=ultimate.x-scaledInt(54,v.w,3840);
    for(auto& b:rows){
        if(b.ja!=L"バリア付与" || b.box.x>=keyX || b.box.right()<=keyX)continue;
        auto& r=b.box;
        if(r.bottom()<=cy-half || r.y>=cy+half)continue;
        if(r.y+r.h/2<cy)r.h=std::max(1,cy-half-r.y);
        else{
            int end=r.bottom();
            r.y=std::min(cy+half,end-1);
            r.h=end-r.y;
        }
        b.lines={r};
        b.singleLine=b.clipped=true;
    }
}

void recoverBarriers(const Frame& f,Rect v,Blocks& rows,const ReadRegion& read){
    if(guideLayout(f,v)!=GuideLayout::Battle)return;
    // The strip below party HP consists of square blue buff icons.
    // Full-page detection sometimes returns them as a row of ideographs.
    auto icons=hud::battleIcons.pixels(v);
    std::erase_if(rows,[&](const Block& b){
        if(!inside(b.box,icons) || b.ja.size()>4)return false;
        int blue=0;
        for(int i=1;i<24;i+=2)for(int j=1;j<12;j+=2){
            int x=b.box.x+i*b.box.w/24,y=b.box.y+j*b.box.h/12;
            auto p=f.pixels()[size_t(y)*f.w+x];
            blue+=(p&255)>90 && (p&255)>(p>>16&255)+32;
        }
        return blue>=12;
    });
    auto skill=hud::barrierSkill.pixels(v);
    if(std::ranges::any_of(rows,[&](const Block& b){return b.ja==L"バリア" && inside(b.box,skill);})){
        for(auto& row:read(f,skill)){
            if(row.ja!=L"バリア")continue;
            std::erase_if(rows,[&](const Block& b){return inside(b.box,skill);});
            row.kind=BlockKind::Ui;
            rows.push_back(std::move(row));
            break;
        }
    }
    if(!has(rows,L"バリア付与") && !has(rows,L"パリア付与"))return;
    // Each icon is a separate source of evidence. Repair a clipped
    // reading only when another complete status confirms the effect.
    auto slots=barrierSlots(f,v);
    if(slots.empty())return;
    // At small sizes the two diacritics can merge. Require a matching
    // shield before changing the reading, including on a joined pair.
    int confirmed=0;
    for(auto& row:rows){
        if(!std::ranges::any_of(slots,[&](Rect r){return inside(r,row.box) || inside(row.box,r);}))continue;
        for(size_t pos=0;(pos=row.ja.find(L"パリア付与",pos))!=Str::npos;pos+=5)row.ja[pos]=L'バ';
        confirmed+=row.ja.contains(L"バリア付与");
    }
    Blocks recovered;
    for(auto slot:slots){
        auto crop=slot;
        int pad=std::max(1,scaledInt(1,v.h,2160));
        crop.y-=pad;
        crop.h+=2*pad;
        // A twelve-pixel line can disappear in a second OCR pass.
        // Two independently located labels plus the same cube and a
        // text-bearing strip identify the other recipients of the buff.
        bool repeated=slot.h<=16 && confirmed>=2 && f.strokeCount(slot)>=25;
        auto readable=[&](Rect area){return std::ranges::any_of(read(f,area),[](const Block& candidate){
            auto& s=candidate.ja;
            return s==L"バリア付与" || s==L"リア付与" || s==L"ア付与";
        });};
        bool found=repeated || readable(crop);
        // At intermediate scales the detector may clip the initial kana.
        if(!found && confirmed && slot.h>16 && slot.h<64){
            int margin=slot.h/6;
            Rect wider{crop.x-margin,crop.y-margin,crop.w+2*margin,crop.h+2*margin};
            if(wider.x>=0 && wider.y>=0 && wider.right()<=f.w && wider.bottom()<=f.h)found=readable(wider);
        }
        if(found)recovered.push_back({BlockKind::Ui,slot,L"バリア付与",{},{slot},true});
    }
    replaceBarriers(rows,recovered);
}
void recoverBattle(const Frame& f,Rect v,Blocks& rows,const ReadRegion& read){
    if(guideLayout(f,v)!=GuideLayout::Battle)return;
    recoverBarriers(f,v,rows,read);
    // A numbered ready prompt is independent of barrier application.
    // Exclude the numbered keycap from the ultimate baseline.
    for(auto& b:rows){
        if(!inside(b.box,hud::barrierRows.pixels(v)))continue;
        // Only remove a numeric key prefix, never a longer action name.
        if(b.ja!=L"必殺技"){
            auto label=b.ja.find_first_not_of(L"0123456789０１２３４５６７８９ 　");
            if(!label || label==Str::npos)continue;
            auto name=std::wstring_view(b.ja).substr(label);
            if(name!=L"必殺技" && name!=L"必救技")continue;
            int width=std::min(b.box.w,scaledInt(188,v.w,3840));
            b.box.x=b.box.right()-width;
            b.box.w=width;
            b.lines={b.box};
            b.clipped=true;
            b.ja=L"必殺技";
        }
        auto r=b.box;
        int pad=scaledInt(6,v.h,2160);
        Rect crop{r.x,r.y-pad,r.w,r.h+2*pad};
        for(const auto& hit:read(f,crop)){
            if(hit.ja!=b.ja)continue;
            b.box=hit.box;
            b.lines={b.box};
            b.clipped=true;
            break;
        }
        protectUltimateKey(rows,v,b.box);
    }
}
}

// Use the other cards' title baselines to re-read a missing line above
// a name. Require the same suffix in the retry before adding anything.
static void recoverCardTitles(const Frame& f,Blocks& rows,const ReadRegion& read){
    auto title=[](const Block& b){return b.ja.ends_with(L"のキオク");};
    if(std::ranges::count_if(rows,title)<3)return;
    Blocks added;
    for(auto& name:rows){
        if(!uiLabel(name.ja) || title(name))continue;
        auto r=name.box;
        int peers=0;
        bool occupied=false;
        for(auto& row:rows){
            auto a=row.box;
            if(a.y>=r.y || r.y-a.y>r.h || abs(a.bottom()-r.y)>r.h/3)continue;
            if(abs(a.x+a.w/2-r.x-r.w/2)<r.h)occupied=true;
            if(title(row))++peers;
        }
        if(occupied || peers<3)continue;
        int pad=3*r.h/4;
        Rect crop{r.x-pad,r.y-7*r.h/4,r.w+2*pad,2*r.h};
        if(crop.x<0 || crop.y<0 || crop.right()>f.w || crop.bottom()>f.h)continue;
        for(auto& hit:read(f,crop)){
            if(!title(hit) || abs(hit.box.bottom()-r.y)>r.h/3)continue;
            hit.kind=BlockKind::Ui;
            added.push_back(std::move(hit));
            break;
        }
    }
    rows.append_range(std::move(added));
}

void recoverUiRegions(const Frame& f,Rect v,Blocks& rows,const ReadRegion& read,bool hasConfidence){
    if(!supportedView(v.w,v.h))return;
    if(homeSpeechVisible(f,v)){
        auto crop=hud::homeSpeech.pixels(v);
        // Suppress the translucent Latin wordmark underneath the speech.
        OwnedFrame mask(crop.w,crop.h);
        for(int y=0;y<crop.h;++y)for(int x=0;x<crop.w;++x){
            auto p=f.pixels()[size_t(y+crop.y)*f.w+x+crop.x];
            int value=std::clamp((luminance(p)-100)*2,0,255);
            mask.data[size_t(y)*crop.w+x]=0xff000000u|uint32_t(value)*0x010101u;
        }
        auto native=read(mask,mask.rect());
        for(auto& b:native){
            b.box.x+=crop.x;b.box.y+=crop.y;
            b.lines={b.box};
            for(auto& ruby:b.ruby){ruby.x+=crop.x;ruby.y+=crop.y;}
        }
        // The faint, occluded link can survive a full-frame pass. Only
        // the bright left-aligned baselines belong to the speaker.
        auto speech=[&](const Block& b){
            return inside(b.box,crop) && b.box.x<crop.x+crop.w/5 &&
                   b.box.h>=v.h/65 && japanese(b.ja) && !b.ja.contains(L"章スタ");
        };
        if(std::ranges::any_of(native,speech)){
            std::erase_if(rows,[&](const Block& b){return inside(b.box,crop);});
            for(auto& row:native)if(speech(row)){
                row.kind=BlockKind::Ui;
                rows.push_back(std::move(row));
            }
        }
    }else if(guideLayout(f,v)==GuideLayout::Home && !has(rows,L"章スタ")){
        for(auto& row:read(f,hud::chapterLink.pixels(v))){
            if(!row.ja.contains(L"章スタ"))continue;
            row.kind=BlockKind::Ui;
            rows.push_back(std::move(row));
            break;
        }
    }
    // A selected Mission tab is gold on a moving gold highlight. Give the
    // native detector just the lettering, excluding the star and red dot.
    auto area=hud::challengeTab.pixels(v);
    auto challenge=[&](const Block& b){
        if(!inside(b.box,area))return false;
        auto label=clean(b.ja);
        repairLabel(label);
        return label==L"チャレンジ";
    };
    if(has(rows,L"ミッション") && has(rows,L"ウィークリー") && std::ranges::none_of(rows,challenge)){
        for(auto& hit:read(f,area)){
            if(!challenge(hit))continue;
            hit.ja=L"チャレンジ";
            std::erase_if(rows,[&](const Block& b){return inside(b.box,area);});
            hit.kind=BlockKind::Ui;
            hit.clipped=hit.singleLine=true;
            rows.push_back(std::move(hit));
            break;
        }
    }
    // WinRT supplies no confidence scores for the masked book pass.
    if(hasConfidence)recoverBook(f,v,rows,read);
    recoverCardTitles(f,rows,read);
    // A final small tsu on an action is an incomplete syllable. Require
    // the original prefix in a wider crop before restoring the lost tail.
    for(auto& row:rows){
        auto r=row.box;
        if(!row.ja.ends_with(L'ッ') || !actionBanner(r,v))continue;
        Rect crop{r.x-r.h/2,r.y-r.h/4,r.w+2*r.h,3*r.h/2};
        if(crop.x<0 || crop.y<0 || crop.right()>f.w || crop.bottom()>f.h)continue;
        for(auto& hit:read(f,crop)){
            if(hit.ja.size()!=row.ja.size()+1 || !hit.ja.starts_with(row.ja))continue;
            row=std::move(hit);
            row.kind=BlockKind::Ui;
            break;
        }
    }
    recoverPartyName(f,centeredView(v),rows,read);
    recoverFormation(f,v,rows,read);
    recoverBattle(f,v,rows,read);
}
}
