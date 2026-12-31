#include "frame_observations.h"
#include "scene_router.h"
#include "ui_ocr.h"
#include "madodra_text_rules.h"

namespace md {
namespace {
using namespace hud::captions;
void addSlots(Blocks& out,const Frame& f,Rect v,std::span<const Slot> slots,Cache* cache=nullptr,bool check=false,const TranslationKeys& keys={}){
    for(auto& slot:slots){
        auto r=hudBox(v,slot.left,slot.top,slot.right,slot.bottom);
        if(check && f.strokeCount(r)<10)continue;
        Str ko=slot.ko;
        if(cache){
            Str key=keys.ui+slot.ja;
            auto old=cache->get(key);
            if(old.empty())cache->set(key,ko);
            else ko=std::move(old);
        }
        out.push_back({BlockKind::Ui,r,slot.ja,std::move(ko),{r},true});
    }
}
}

Blocks storyGuides(const Frame& f,Rect v,Cache* cache,const TranslationKeys& keys){
    auto layout=guideLayout(f,v);
    Blocks out;
    if(playerStrip(layout)){
        addSlots(out,f,v,playerSlots(layout),cache,false,keys);
        return out;
    }
    if(layout!=GuideLayout::Story && layout!=GuideLayout::ShortStory)return {};
    addSlots(out,f,v,std::span(story).subspan(layout==GuideLayout::Story?0:2),cache,true,keys);
    return out;
}

namespace {
std::span<const Slot> battleSlots(GuideLayout layout){
    using enum GuideLayout;
    switch(layout){
    case Cinema:return cinema;
    case PauseOnly:return std::span(cinema).last(1);
    case Battle:return battle;
    case Tab:return std::span(target).first(5);
    case SingleTab:return std::span(target).subspan(1,4);
    case Target:return target;
    case SingleTarget:return std::span(target).subspan(1);
    default:return {};
    }
}

void commandButtons(Blocks& rows,Rect v){
    // A glowing expanded ring can light both compact probes. Preserve
    // the measured large baseline and fill only the missing small slot.
    for(auto& slot:compactButtons){
        bool attack=slot.ja==std::wstring_view(L"通常攻撃");
        auto zone=attack?hud::attackLabel.pixels(v):hud::skillLabel.pixels(v);
        auto expanded=std::ranges::find_if(rows,[&](const Block& b){
            return b.ja==slot.ja && inside(b.box,zone) &&
                   b.box.w>scaledInt(attack?215:246,v.w,3840) &&
                   b.box.y+b.box.h/2>=v.y+scaledInt(attack?1905:1715,v.h,2160);
        });
        Rect r=expanded==rows.end()?hudBox(v,slot.left,slot.top,slot.right,slot.bottom):expanded->box;
        std::erase_if(rows,[&](const Block& b){return inside(b.box,zone);});
        rows.push_back({BlockKind::Ui,r,slot.ja,slot.ko,{r},true});
    }
}
// Keep erasure and text inside the value slots. The 5S detector can
// include both stages and their arrow in a single horizontal box.
void liberationCaptions(Blocks& rows,Rect v){
    if(std::ranges::none_of(rows,[](const Block& b){return b.ja==L"魔力解放";}))return;
    const auto left=hud::statLeft.pixels(v),right=hud::statRight.pixels(v);
    auto place=[](Block& b,Rect r){
        b.box=r;
        b.lines={r};
        b.clipped=b.singleLine=true;
    };
    const auto initial=rows.size();
    for(size_t i=0;i<initial;++i){
        auto& b=rows[i];
        if(b.ja==L"攻撃力")place(b,hud::attackStat.pixels(v));
        else if(b.ja==L"防御力")place(b,hud::defenseStat.pixels(v));
        else if(inside(b.box,united(left,right)) && b.ja.contains(L"段階")){
            auto end=b.ja.find(L"段階")+2;
            if(b.ja.find(L"段階",end)==Str::npos){
                place(b,b.box.x+b.box.w/2<v.x+v.w/2?left:right);
                continue;
            }
            auto start=b.ja.find_first_of(L"0123456789０１２３４５６７８９",end);
            if(start==Str::npos)continue;
            Block after{BlockKind::Ui,right,b.ja.substr(start),{}};
            place(after,right);
            b.ja.resize(end);
            b.ko.clear();
            place(b,left);
            rows.push_back(std::move(after));
        }
    }
}
void rewardCaptions(Blocks& rows,const Frame& f,Rect v,const Foreground& front){
    if(front.reward==RewardPanel::Stats)liberationCaptions(rows,v);
    // The intro contains a single moving plaque. Never combine its title
    // with the blurred result or the outgoing stat table.
    bool opening=front.reward==RewardPanel::Opening;
    if(opening || front.reward==RewardPanel::Limit){
        auto title=opening?front.bounds:hud::rewardTitle.pixels(v);
        bool confirmed=false;
        for(const auto& row:rows){
            if(!inside(row.box,title))continue;
            if(row.ja!=L"限界突破")return;
            confirmed=true;
        }
        if(!confirmed || front.close)return;
        if(opening){
            auto r=hudBox(v,1560,2*front.titleY-100,2280,2*front.titleY+100);
            rows={{BlockKind::Ui,r,L"限界突破",L"한계 돌파",{r},true}};
            return;
        }
    }
    bool result=front.reward==RewardPanel::Result;
    if(result)v=resultView(f,v);
    bool limit=front.reward==RewardPanel::Limit;
    std::erase_if(rows,[&](const Block& b){
        auto r=b.box;
        if(guideRow(r,v) || r.y>=v.y+v.h*85/100 || b.ja.contains(L"タップして次へ"))return true;
        if(result)return b.ja.contains(L"限界突破") || b.ja.contains(L"攻撃力") ||
                         b.ja.contains(L"防御") || inside(r,hud::resultStats.pixels(v));
        return limit && (inside(r,hud::limitTitle.pixels(v)) ||
                         inside(r,hud::limitStats.pixels(v)));
    });
    if(limit){
        auto first=rows.size();
        addSlots(rows,f,v,panel,nullptr,true);
        for(;first<rows.size();++first)rows[first].clipped=true;
    }
    addSlots(rows,f,v,std::span(advance).subspan(limit || front.toast || front.reward==RewardPanel::Stats?0:result?1:2,1),nullptr,true);
    if(front.advance)addSlots(rows,f,v,std::span(advance).last(1));
}

void pathCaptions(Blocks& rows,const Frame& f,Rect v,const MapHud& hud){
    if(hud.path==PathChoice::Single){
        // The sword and the power value share the two labels' baseline.
        // Give each caption its own bounds, even when OCR joins the number.
        std::erase_if(rows,[&](const Block& b){
            return inside(b.box,hud::singlePath.pixels(v)) ||
                   inside(b.box,hud::singlePower.pixels(v));
        });
        addSlots(rows,f,v,power,nullptr,true);
        addSlots(rows,f,v,std::span(paths).first(1),nullptr,true);
        return;
    }
    // Never let full-screen OCR recapture the swords during the interval
    // between Q/E fading and the lower balloon closing.
    std::erase_if(rows,[&](const Block& b){
        return inside(b.box,hud::pairedPaths.pixels(v)) ||
               inside(b.box,hud::pathDetails.pixels(v)) ||
               (!hud.bubble && inside(b.box,pathBubble.pixels(v)));
    });
    if(hud.bubble)addSlots(rows,f,v,std::span(paths).subspan(hud.path==PathChoice::Pair?1:3),nullptr,true);
}
}
void autoFormationElements(Blocks& rows,const Frame& f,Rect v){
    auto attr=std::ranges::find_if(rows,[&](const Block& b){
        return b.ja==L"属性" && inside(b.box,hud::formationAttribute.pixels(v));
    });
    if(attr==rows.end() || std::ranges::none_of(rows,[](const Block& b){return b.ja==L"自動編成の対象" || b.ja==L"<自動編成>";}))return;
    auto hasGlyphInk=[&](Rect box){
        if(box.w<3 || box.h<3 || box.x<0 || box.y<0 || box.right()>f.w || box.bottom()>f.h)return false;
        int stepY=std::max(1,box.h/16),stepX=std::max(1,box.w/16);
        int lit=0,total=0,litRows=0,litCols=0;
        std::vector<uint8_t> cols(size_t(box.w),0);
        for(int y=box.y;y<box.bottom();y+=stepY){
            bool rowLit=false;
            auto row=f.pixels().data()+size_t(y)*f.w;
            for(int x=box.x;x<box.right();x+=stepX){
                bool bright=luminance(row[x])>165;
                lit+=bright;++total;
                if(bright){rowLit=true;cols[size_t(x-box.x)]=1;}
            }
            litRows+=rowLit;
        }
        for(auto c:cols)litCols+=c;
        int minRows=std::clamp(box.h/8,2,4),minCols=std::clamp(box.w/10,2,4);
        return total>0 && lit*100>=total*2 && lit*100<=total*55 && litRows>=minRows && litCols>=minCols;
    };
    const int baseY=scaledInt(attr->box.y-v.y,2160,v.h);
    for(const auto& e:elements){
        int top=baseY+e.dy,bottom=top+90;
        if(top<380 || bottom>1620)continue;
        auto glyphProbe=hudBox(v,e.x+8,top+10,e.x+92,bottom-10);
        if(!hasGlyphInk(glyphProbe))continue;
        auto r=hudBox(v,e.x,top,e.x+160,bottom);
        std::erase_if(rows,[&](const Block& b){
            return b.ja.size()<=2 && inside(b.box,hudBox(v,e.x-15,top-8,e.x+175,bottom+8));
        });
        rows.push_back({BlockKind::Ui,r,e.ja,e.ko,{r},true});
    }
}
void applyHudCaptions(const Frame& f,Rect v,Blocks& rows,bool skills){
    // Only keyboard layouts can recover key legends from Latin guide OCR.
    if(!inputProfile(f).keyboard)std::erase_if(rows,[&](const Block& row){
        return row.ko.empty() && guideRow(row.box,v) && !japanese(row.ja);
    });
    auto layout=guideLayout(f,v);
    auto fixed=battleSlots(layout);
    const auto surface=battleSurface(f,v);
    if(surface!=BattleSurface::None && surface!=BattleSurface::Ordinary){
        std::erase_if(rows,[&](const Block& b){
            return (inside(b.box,hud::attackLabel.pixels(v)) || inside(b.box,hud::skillLabel.pixels(v))) &&
                   (b.ja==L"通常攻撃" || b.ja==L"戦闘スキル" || b.ja==L"戦闘ス");
        });
    }
    if(surface==BattleSurface::Ordinary && layout==GuideLayout::Battle && compactCommands(f,v))commandButtons(rows,v);
    if(skills){
        if(actionStrip(layout))addSlots(rows,f,v,fixed);
        return;
    }
    auto front=foreground(f,v);
    if(front.toast && layout==GuideLayout::Corridor)return;
    if(front.reward!=RewardPanel::None && layout!=GuideLayout::Corridor){
        rewardCaptions(rows,f,v,front);
        return;
    }
    if((front.bounds.w || front.close) && layout!=GuideLayout::Corridor){
        autoFormationElements(rows,f,v);
        if(inputProfile(f).keyboard)splitGuides(f,v,rows);
        return;
    }
    if(layout==GuideLayout::None)autoFormationElements(rows,f,v);
    if(!inputProfile(f).keyboard)return;
    bool shopEvidence=layout==GuideLayout::Home && std::ranges::any_of(rows,[&](const Block& b){
        return (inside(b.box,hud::navigation.pixels(v)) &&
                (textRules::containsAny(b.ja,textRules::legal))) ||
               (inside(b.box,hud::shopOffer.pixels(v)) &&
                (textRules::containsAny(b.ja,textRules::offers)));
    });
    if(layout==GuideLayout::Home && !shopEvidence)fixed=home;
    if(layout==GuideLayout::Corridor)fixed=corridor;
    // Bubble dialogue reuses the observatory shortcuts without the bars.
    // Anchor to their native slots when OCR merges fast-forward and skip.
    if(fixed.empty() && storyKeyboard(f,v)==GuideLayout::ShortStory && f.speechPanel(v).w)
        fixed=std::span(story).subspan(2);
    bool targeting=layout==GuideLayout::Target || layout==GuideLayout::SingleTarget;
    if(!fixed.empty()){
        std::erase_if(rows,[&](const Block& b){
            return guideRow(b.box,v) || (targeting && inside(b.box,hud::targetCancel.pixels(v))) ||
                   (layout==GuideLayout::Home && inside(b.box,hud::homeFooter.pixels(v)));
        });
        addSlots(rows,f,v,fixed);
        if(targeting)addSlots(rows,f,v,ultimate);
        if(layout==GuideLayout::Tab || layout==GuideLayout::SingleTab)
            addSlots(rows,f,v,std::span(tabs).subspan(layout==GuideLayout::SingleTab?1:0,1));
        if(layout==GuideLayout::Home && !shopEvidence)addSlots(rows,f,v,homeTiles);
    }else splitGuides(f,v,rows);
    if(gachaMenu(f,v)){
        // The mouse wheel can swallow the adjacent Q/E caption entirely.
        // Restore only occupied slots, after OCR keycap segmentation.
        for(const Slot& s:gachaControls){
            auto area=hudBox(v,s.left,s.top,s.right,s.bottom);
            if(f.strokeCount(area)<22)continue;
            std::erase_if(rows,[&](const Block& b){return guideRow(b.box,v) && inside(b.box,area);});
            rows.push_back({BlockKind::Ui,area,s.ja,s.ko,{area},true});
        }
    }
    std::optional<MapHud> scratch;
    const auto& hud=FrameAnalysis::mapFor(f,v,scratch);
    if(layout==GuideLayout::Corridor || hud.path==PathChoice::Single)pathCaptions(rows,f,v,hud);
}
}
