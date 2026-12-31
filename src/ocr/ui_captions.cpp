#include "scene_router.h"
#include "hud_sampler.h"
#include "ui_text_detail.h"
#include "madodra_text_rules.h"

namespace md {
using namespace ui_detail;
namespace {
void fitAction(Block& b,Rect view){
    auto r=b.box;
    if(!actionBanner(r,view) || b.ja.contains(L'\n') || !japanese(b.ja))return;
    // Centers of the attack, ultimate and battle-skill rings. Every
    // element uses the same prefix cell, including monochrome status icons.
    int y=scaledInt(r.y+r.h/2-view.y,2160,view.h);
    int center=y<1360?3554:y<1450?3244:3164;
    if(abs(scaledInt(r.x+r.w/2-view.x,3840,view.w)-center)>138)return;
    if((b.ja==L"パリ" || b.ja==L"バリ") && y<1360){
        b.ja=L"バリア";
        b.box=hud::skillText.pixels(view);
        b.lines={b.box};
    }
    // Ignore trailing sparkles before computing the width. A leading
    // glyph is removable only for an unambiguous complete action name.
    while(!b.ja.empty() && std::wstring_view(L"°☆✦◇").contains(b.ja.back()))b.ja.pop_back();
    // Only trim a decoration when the OCR box reaches the icon cell and
    // the remaining text is a complete action. Never remove a kana/kanji.
    for(std::wstring_view label:{L"単体攻撃",L"全体攻撃",L"隣接攻撃",L"バリア",L"シールド",
                                 L"スピードアップ",L"被ダメカット",L"被ダメアップ",L"攻撃力アップ",L"MP回復",L"HP回復",L"全回復",L"裂傷"}){
        if(b.ja==label)break;
        if(b.ja.size()!=label.size()+1 || !b.ja.ends_with(label) ||
           !std::wstring_view(L"☆✦◇◆◎◯○°").contains(b.ja.front()))continue;
        int iconEnd=view.x+scaledInt(center+16-int(label.size())*28,view.w,3840);
        if(r.x<iconEnd && r.right()>iconEnd+r.h)b.ja=label;
        break;
    }
    int width=0;
    std::wstring_view glyphs=b.ja;
    while(!glyphs.empty()){
        width+=takeScalar(glyphs)<128?41:56;
        if(width>480)return;
    }
    int left=view.x+scaledInt(center+32-width/2,view.w,3840);
    inset(b,left);
    b.clipped=true;
    b.battleBanner=true;
}
void countdown(Block& b){
    auto& s=b.ja;
    if(!s.starts_with(L"あと") || !s.ends_with(L"日") || s.size()<4 || s.size()>6)return;
    auto days=s.substr(2,s.size()-3);
    for(auto& ch:days){
        if(ch>=L'０' && ch<=L'９')ch=wchar_t(ch-L'０'+L'0');
        if(ch<L'0' || ch>L'9')return;
    }
    b.ko=days+L"일 남음";
}
// In a reward layout the left cell is an icon. Accept only a bounded
// OCR prefix and strip repeated fragments after an episode number.
void rewardText(Str& s){
    for(std::wstring_view start:textRules::rewardTitles){
        auto pos=s.find(start);
        if(pos>3 || s.find_first_not_of(L"目j田日密宙！!E空宅 ")<pos)continue;
        s.erase(0,pos);
        if(auto ep=s.find(L"Episode");ep!=Str::npos){
            auto end=s.find_first_not_of(L"0123456789",ep+7);
            if(end!=Str::npos && end>ep+7 && s.find_first_not_of(L"者たち",end)==Str::npos)s.resize(end);
        }else if(s.ends_with(L"者たち者たち"))s.resize(s.size()-3);
        break;
    }
}

void pickup(const Frame& f,Block& b,Rect v){
    inset(b,v.x+scaledInt(176,v.w,3840));
    b.clipped=true;
    rewardText(b.ja);
    // A truncated Episode pickup uses a three-dot suffix. CTC often
    // collapses the adjacent identical marks into one.
    if(auto ep=b.ja.rfind(L"Episod");ep!=Str::npos && ep+6<b.ja.size() &&
       b.ja.find_first_not_of(L".…",ep+6)==Str::npos){
        while(ep && (b.ja[ep-1]==L' ' || b.ja[ep-1]==L'　'))--ep;
        b.ja.replace(ep,Str::npos,L"Episod...");
    }
    if(b.ja.starts_with(L"巴ェンハンスグロウ"))b.ja.replace(0,2,L"エ");
    if(b.ja.starts_with(L"ェンハンスグロウ"))b.ja.front()=L'エ';
    for(std::wstring_view item:textRules::pickupItems){
        auto pos=b.ja.find(item);
        if(pos==Str::npos)continue;
        auto digits=b.ja.substr(pos+item.size());
        auto first=digits.find_first_not_of(L"×xX*＊ ");
        if(first==Str::npos || digits.find_first_not_of(L"0123456789",first)!=Str::npos)continue;
        auto count=digits.substr(first);
        b.ja=Str(item)+L"×"+count;
        // The detector sometimes includes the quantity in its transcription
        // but stops the box at ×. Measure the last bright column on this row.
        int mid=b.box.y+b.box.h/2;
        int half=std::max(2,scaledInt(30,v.h,2160)),right=b.box.right();
        for(int x=b.box.x;x<v.x+scaledInt(924,v.w,3840);++x){
            int hits=0;
            for(int y=mid-half;y<=mid+half;++y)hits+=luminance(f.pixels()[size_t(y)*f.w+x])>175;
            if(hits>=std::max(1,half/8))right=std::max(right,x+std::max(2,half/4));
        }
        b.box.w=right-b.box.x;
        b.lines={b.box};
        auto label=glossaryLabel(Str(item));
        if(!label.empty())b.ko=label+L" × "+count;
    }
}
void homeCaptions(const Frame& f,Blocks& rows,Rect v){
    Block speech{BlockKind::Ui,{}, {},{}};
    const bool talking=homeSpeechVisible(f,v);
    if(talking){
        auto crop=hud::homeSpeech.pixels(v);
        std::erase_if(rows,[&](const Block& b){
            if(!inside(b.box,crop))return false;
            if(b.box.x<crop.x+crop.w/5 && japanese(b.ja) && !b.ja.contains(L"章スタ")){
                for(auto c:b.ja)if(c!=L'\n')speech.ja+=c;
                if(b.lines.empty())speech.lines.push_back(b.box);
                else speech.lines.append_range(b.lines);
                speech.ruby.append_range(b.ruby);
            }
            return true;
        });
        speech.box=crop;
        speech.leading=speech.clipped=true;
    }
    auto logo=hud::homeLogo.pixels(v);
    auto snsLogo=hud::snsLogo.pixels(v);
    auto snsLink=hud::snsLink.pixels(v);
    bool hasSns=std::ranges::any_of(rows,[&](const Block& b){
        return inside(b.box,snsLink) && (b.ja.contains(L"公式SNS") || b.ja.contains(L"式サイト"));
    });
    auto center=hud::homeNotice.pixels(v);
    std::erase_if(rows,[&](const Block& b){
        if(inside(b.box,logo) || textRules::matches(b.ja,textRules::homeNoise))return true;
        if(inside(b.box,snsLogo) && hasSns && b.lines.size()<=1 && !b.ja.contains(L'\n') &&
           !b.ja.contains(L"SNS") && !b.ja.contains(L"サイト"))return true;
        // The unlock text can remain faintly detectable after its panel
        // is gone. A fresh Home pass must never resurrect it.
        return inside(b.box,center) && textRules::containsAny(b.ja,textRules::homeNotice);
    });
    for(auto& b:rows){
        countdown(b);
        if((b.ja==L"ころの器" || b.ja==L"こころの器") &&
           inside(b.box,hud::homeButton.pixels(v))){
            b.ja=L"こころの器";
            b.ko=L"마음의 그릇";
            b.box=hud::homeButtonText.pixels(v);
            b.lines={b.box};
            b.clipped=true;
        }
        const bool touch=!inputProfile(f).keyboard;
        if(touch && inside(b.box,hud::navigation.pixels(v)) &&
           (textRules::matches(b.ja,textRules::homeLinks) || b.ja==L"ショップ" || b.ja==L"ガチャ")){
            if(b.ja==L"ショップ")b.ko=L"상점";
            b.singleLine=b.clipped=true;
            // Recognition padding includes the bottom of the icon above.
            const int h=std::min(b.box.h,scaledInt(60,v.h,2160));
            b.inkHeight=std::min(h,scaledInt(43,v.h,2160));
            b.box.y+=(b.box.h-h)/2;
            b.box.h=h;
            b.lines={b.box};
        }
        if(b.ja==L"限定キオクピックアッ")b.ja+=L'プ';
        const auto chapterView=touch?resultView(f,v):centeredView(v);
        const bool touchLink=touch && inside(b.box,hudBox(chapterView,3090,680,3620,840));
        if((b.ja.starts_with(L"3章スタ") || (touchLink && b.ja==L"3章ス")) &&
           inside(b.box,hud::chapterPromo.pixels(chapterView))){
            b.ja=L"3章スタート";
            if(touchLink){
                // The touch chevron sits beyond the final ト. Desktop's
                // chapterLinkText ends near the middle of this button.
                b.box=hudBox(chapterView,3200,727,3578,792);
                b.lines={b.box};
                b.inkHeight=scaledInt(47,v.h,2160);
                b.clipped=b.singleLine=true;
            }else if(!touch && inside(b.box,hud::chapterLink.pixels(chapterView))){
                auto link=hud::chapterLinkText.pixels(chapterView);
                b.box=united(b.box,link);
                b.box.w=link.right()-b.box.x;
                b.lines={b.box};
                b.clipped=true;
            }
        }
        if(!b.ja.ends_with(L"受取") || b.ja.find_first_not_of(L"F日 ")!=b.ja.size()-2)continue;
        b.ja=L"受取";b.ko=L"수령";b.clipped=true;
        inset(b,b.box.right()-scaledInt(123,v.w,3840));
    }
    if(!speech.ja.empty())rows.push_back(std::move(speech));
}
// Repeated punctuation collapses in CTC. Restore three dots only when
// the light bubble actually shows three small, evenly spaced dark marks.
static bool trailingDots(const Frame& f,Rect r){
    if(r.h<8 || r.w<4*r.h || r.x<0 || r.y<0 || r.right()>f.w || r.bottom()>f.h)return false;
    std::array<int,3> centers{};
    int count=0,edge=r.right(),top=r.h,bottom=-1;
    for(int x=r.right()-1;x>=r.right()-4*r.h;--x){
        bool dark=false;
        for(int y=0;y<r.h;++y)if(luminance(f.pixels()[size_t(r.y+y)*f.w+x])<180){
            top=std::min(top,y);bottom=std::max(bottom,y);dark=true;
        }
        if(dark)continue;
        if(bottom>=0){
            if(bottom-top+1>r.h/3 || edge-x-1>r.h/3 || abs(top+bottom-r.h)>r.h/3)return false;
            centers[count++]=(x+edge)/2;
            if(count==3){
                int step=centers[0]-centers[1];
                return step>=r.h/2 && step<=r.h*3/2 && abs(centers[1]-centers[2]-step)<=r.h/6;
            }
            top=r.h;bottom=-1;
        }
        edge=x;
    }
    return false;
}
void corridorCaptions(const Frame& f,Rect v,Blocks& rows){
    auto counter=hud::counter.pixels(v);
    std::erase_if(rows,[&](const Block& b){
        return inside(b.box,counter) && b.ja.contains(L'/') && iswdigit(b.ja.back());
    });
    for(auto& b:rows){
        if(inside(b.box,pickupBand.pixels(v)))pickup(f,b,v);
        if(inside(b.box,pathBubble.pixels(v))){
            std::replace(b.ja.begin(),b.ja.end(),L'·',L'・');
            auto end=b.ja.find_last_not_of(L"・．…")+1;
            if(end && end<b.ja.size() && b.ja.size()-end<3 && trailingDots(f,b.box))
                b.ja.replace(end,Str::npos,L"・・・");
        }
    }
}
void resultCaptions(const Frame& f,Rect v,Blocks& rows,RewardPanel panel){
    v=resultView(f,v);
    auto column=hud::resultColumn.pixels(v);
    for(auto& b:rows){
        if(b.ja.starts_with(textRules::memoryTitle) && inside(b.box,column) && b.box.x<v.x+v.w*3/10){
            inset(b,v.x+scaledInt(1008,v.w,3840));
            b.clipped=true;
        }
        if(b.ja==L"プレイヤーLv.UP")b.ja=L"プレイヤーLv. UP";
        if(b.ja.ends_with(L" Rank UP") && b.ko.empty()){
            auto key=b.ja;
            key.erase(key.size()-8,1);
            b.ko=glossaryLabel(key);
        }
        // The outgoing limit-break plaque can overlap the incoming book
        // and portrait on the first Result frame. Drop its level suffix.
        if(panel==RewardPanel::Limit && inside(b.box,column)){
            if(b.ja.starts_with(L"もう何も恐くなEpisode"))b.ja.insert(7,L"い");
            auto suffix=b.ja.find(L"界突破Lv.");
            if(suffix!=Str::npos && b.ja.starts_with(textRules::rewardTitles[1]))b.ja.resize(suffix);
        }
        bool memory=textRules::containsAny(b.ja,textRules::memoryItems);
        if(memory && inside(b.box,pickupBand.pixels(v)))pickup(f,b,v);
        if(!inside(b.box,column))continue;
        if(panel!=RewardPanel::Result && !(memory && b.box.x<v.x+v.w*3/10))continue;
        bool heading=b.ja.contains(textRules::memoryTitle);
        if(!heading)rewardText(b.ja);
        inset(b,v.x+scaledInt(heading?1008:1070,v.w,3840));
        b.clipped=true;
    }
}
// The two command labels use the same center throughout the Tab
// animation. Once the measured baseline is near its resting position,
// recover the full width even if the last kana fell outside the OCR box.
void commandCaption(Block& b,Rect v,CommandSelection selected){
    bool skill=b.ja==L"戦闘スキル" || b.ja==L"戦闘ス";
    if((!skill && b.ja!=L"通常攻撃") || selected==CommandSelection::None)return;
    bool large=skill==(selected==CommandSelection::Skill);
    int cx=skill?3554:3164;
    int cy=skill?(large?1739:1695):(large?1933:1880);
    auto r=b.box;
    if(abs(scaledInt(r.x+r.w/2-v.x,3840,v.w)-cx)>70 ||
       abs(scaledInt(r.y+r.h/2-v.y,2160,v.h)-cy)>17)return;
    int half=skill?(large?164:108):(large?132:92);
    int pad=large?39:33;
    b.box=hudBox(v,cx-half,cy-pad,cx+half,cy+pad);
    b.lines={b.box};
    b.clipped=true;
    if(skill)b.ja=L"戦闘スキル";
    b.ko=skill?L"전투 스킬":L"일반 공격";
}
void battleCaptions(const Frame& f,Blocks& rows,Rect v,GuideLayout layout){
    // A disappearing tooltip can remain legible to the recognizer after
    // its white text has faded below readable contrast.
    std::erase_if(rows,[&](const Block& b){
        if(!inside(b.box,skillAreas[0].pixels(v)) || !b.ja.contains(L"ダメージ"))return false;
        auto ink=f.hash(b.box,true,false);
        return std::ranges::count_if(ink,[](auto value){return value>=120;})<20;
    });
    if(layout==GuideLayout::Target || layout==GuideLayout::SingleTarget)
        std::erase_if(rows,[&](const Block& b){return b.box.x<v.x+v.w/2 && (b.ja==L"国3" || b.ja==L"国３");});
    auto selected=layout==GuideLayout::Tab || layout==GuideLayout::SingleTab?
        underlinedCommand(f,v):CommandSelection::None;
    for(auto& b:rows){
        commandCaption(b,v,selected);
        if(b.ja==L"戦闘ス" && inside(b.box,hud::battleSkill.pixels(v)))b.ja=L"戦闘スキル";
        fitAction(b,v);
    }
}
}
void fitBattleAction(Block& b,Rect v){fitAction(b,v);}
void finishUi(const Frame& f,Rect v,Blocks& rows,bool skills){
    auto layout=guideLayout(f,v);
    if(!skills){
        auto front=foreground(f,v);
        if(front.bounds==hud::skillCard.pixels(v)){
            // The actual OCR stays inside the card. Restore only the
            // verified fixed close guide, keeping BS/Esc untouched.
            hud_detail::Hud h{f,v};
            if(inputProfile(f).keyboard && h.skillCloseGuide()!=hud_detail::SkillGuide::Missing && h.bright(1822,1030,77,30,155)>2){
                auto r=hudBox(v,3640,2055,3798,2138);
                rows.push_back({BlockKind::Ui,r,L"閉じる",L"닫기",{r},true,false,true});
            }
            return;
        }
        auto navBand=hud::navigation.pixels(v);
        int navHits=0;
        bool shopEvidence=false;
        for(const auto& b:rows){
            if(inside(b.box,navBand)){
                navHits+=textRules::matches(b.ja,textRules::homeLinks) || b.ja==L"ショップ" || b.ja==L"ガチャ";
                shopEvidence|=textRules::containsAny(b.ja,textRules::legal);
            }
            shopEvidence|=inside(b.box,hud::shopOffer.pixels(v)) &&
                          (textRules::containsAny(b.ja,textRules::offers));
        }
        bool homeNav=!front.bounds.w && !front.close && !shopEvidence && navHits>=2 &&
                     std::ranges::any_of(rows,[&](const Block& b){return b.ja==textRules::homeEntry && inside(b.box,navBand);});
        // During the fade the numeric stamina row is already filtered.
        // Require a fully read chapter and an independent event countdown.
        const auto content=resultView(f,v);
        const bool earlyHome=!homeNav && !inputProfile(f).keyboard && !front.close &&
            std::ranges::any_of(rows,[&](const Block& b){
                return b.ja==L"3章スタート" && inside(b.box,hudBox(content,3090,680,3620,840));
            }) && std::ranges::any_of(rows,[&](const Block& b){
                return b.ja.starts_with(L"あと") && (b.ja.ends_with(L"日") || b.ja.ends_with(L"時間")) &&
                       inside(b.box,hudBox(content,180,840,960,960));
            });
        if((layout==GuideLayout::Home || homeNav || earlyHome) && !front.bounds.w && !shopEvidence)homeCaptions(f,rows,v);
        else if(layout==GuideLayout::Corridor && !front.toast)corridorCaptions(f,v,rows);
        else if(SceneRouter::anchors(f,v)==SceneKind::BattleCommand)battleCaptions(f,rows,v,layout);
        else resultCaptions(f,v,rows,front.reward);
    }
    applyHudCaptions(f,v,rows,skills);
    // The incoming attack can slide under the SP warning. Give the
    // foreground warning exclusive use of the overlapping pixels.
    auto warning=std::ranges::find(rows,L"SPが足りません",&Block::ja);
    if(warning!=rows.end() && inside(warning->box,skillAreas[0].pixels(v))){
        auto r=warning->box;
        std::erase_if(rows,[&](const Block& b){
            return b.ja==L"通常攻撃" && b.box.x<r.right() && b.box.right()>r.x &&
                   b.box.y<r.bottom() && b.box.bottom()>r.y;
        });
    }
    if(!skills && supportedView(v.w,v.h)){
        bool rank=std::ranges::any_of(rows,[&](const Block& b){return rankHeading(b,v);});
        std::erase_if(rows,[&](const Block& b){return malformedRank(b.ja) || (!rank && rankDescription(b,v));});
        for(auto& b:rows)if(b.ja.contains(L"火星") || b.ja.contains(L"ぶらり旅")){
            Str joined=b.ja;
            std::erase(joined,L'\n');
            if(joined==L"ボクとあの子の火星ぶらり旅")b.ko=glossaryLabel(joined);
        }
    }
}
}
