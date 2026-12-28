#include "ui_ocr.h"
#include "scene_router.h"
namespace md {
namespace {
int mean(const Frame& f,Rect r){
    int sum=0;
    for(int y=1;y<24;y+=2)for(int x=1;x<48;x+=2)
        sum+=luminance(f.pixels()[size_t(r.y+y*r.h/24)*f.w+r.x+x*r.w/48]);
    return sum/288;
}
bool kana(wchar_t c){return (c>=L'ぁ' && c<=L'ゖ') || (c>=L'ァ' && c<=L'ヺ');}
bool protectedCommand(const Str& s) {
    if(s.empty())return false;
    if(knownUiTerm(s))return true;
    if(s.size()>2)return false;
    static constexpr std::wstring_view common[]={L"戻",L"次",L"前",L"戻る",L"次へ",L"編成",L"挑戦",
        L"強化",L"一覧",L"詳細",L"有償",L"無償",L"報酬",L"購入",L"決定",L"確認",L"倍速",L"装備",L"育成",
        L"設定",L"売却"};
    return std::ranges::find(common,s)!=std::end(common);
}
bool tail(const Str& a,const Str& b){
    if(a.size()<2 || b.empty() || !kana(b.front()) || a.ends_with(L"。"))return false;
    return b.size()==1 || (b.size()<=4 && b.ends_with(L"。") && (a.size()>=6 || a.ends_with(L"優し")));
}
// CTC sometimes drops the entire last line of a wrapped word. Only restore a
// known completion when the first cell below it contains an isolated glyph.
void recoverTail(const Frame& f,Rect view,Block& b){
    auto r=b.lines.back();
    wchar_t c=b.ja.ends_with(L"強化す")?L'る':b.ja.ends_with(L"ナマエのセンタ")?L'ク':0;
    if(!c || r.h<10 || r.h>view.h/16 || r.w<6*r.h)return;
    Rect cell{r.x,r.bottom(),r.h,r.h};
    if(cell.bottom()>view.bottom() || cell.right()+r.h>view.right())return;
    int first=0,next=0,n=0;
    for(int y=cell.y+r.h/8;y<cell.bottom()-r.h/8;y+=2){
        auto row=f.pixels().data()+size_t(y)*f.w;
        for(int x=cell.x;x<cell.right();x+=2){
            first+=luminance(row[x])>170;next+=luminance(row[x+r.h])>170;++n;
        }
    }
    if(first*100>=n*4 && first*2<n && next*50<n){
        b.ja+=c;b.box=united(b.box,cell);b.lines.push_back(cell);
    }
}
void inset(Block& b,int left){
    if(left<=b.box.x || left>=b.box.right())return;
    b.box.w=b.box.right()-left;
    b.box.x=left;
    b.lines={b.box};
}
void stripIcon(Block& b){
    auto& s=b.ja;
    using V=std::wstring_view;
    if(s.size()<2)return;
    constexpr V label=L"限界突破Lv";
    if(s.starts_with(label)){
        size_t end=label.size()+(s.starts_with(L"限界突破Lv.")?1:0);
        auto suffix=V(s).substr(end);
        auto icons=std::ranges::count_if(suffix,[](wchar_t c){return V(L"Xx×").contains(c);});
        // Some recognizers omit the icons but still return their full box.
        // A GPU row can pass this filter again during UI grouping.
        if((!b.clipped && suffix.empty() && b.box.w>6*b.box.h) || (icons>=2 && suffix.find_first_not_of(L"Xx× 　")==V::npos)){
            // Latin Lv. takes about one and a half cells. Each butterfly
            // occupies more than a full em, including its spacing.
            s.resize(end);
            b.box.w=std::max(1,b.box.w*11/(11+3*(icons?int(icons):5)));
            b.lines={b.box};
            b.clipped=true;
        }
        return;
    }
    auto rest=V(s).substr(1);
    size_t count=0;
    if(V(L"Xx滋孤A").contains(s.front()) && rest==L"推奨")count=1;
    if(V(L"スAč路ハ").contains(s.front()) && (rest==L"パーティ" || rest==L"パーテイ")){
        s.back()=L'ィ';count=1;
    }
    if(s==L"+バトル情報" || s==L"☆シールド")count=1;
    // A book or memory icon contributes one cell even when decoded as two letters.
    for(V prefix:{L"目j",L"目",L"日",L"田",L"(",L"（",L")",L"）",L"図 ",L"() ",L"()",L"(）"}){
        if(!s.starts_with(prefix))continue;
        auto title=V(s).substr(prefix.size());
        if(title.starts_with(L"もう何も恐くない") || title.starts_with(L"記憶の光"))count=prefix.size();
    }
    if(!count)return;
    s.erase(0,count);
    if(s.starts_with(L"記憶の光")){
        std::erase(s,L' ');
        std::replace(s.begin(),s.end(),L'(',L'（');
        std::replace(s.begin(),s.end(),L')',L'）');
    }
    inset(b,b.box.x+b.box.w/int(s.size()+1));
}
}
bool rankHeading(const Block& b,Rect v){
    return b.ja.contains(L"Rank") && b.ja.contains(L"UP") && inside(b.box,hudBox(v,750,460,3100,1000));
}
bool rankDescription(const Block& b,Rect v){
    return inside(b.box,hudBox(v,500,1030,3400,1470)) &&
           (b.ja.contains(L"Rankは") || b.ja.contains(L"Rankの報酬") || b.ja.starts_with(L"トRa"));
}
static bool malformedRank(std::wstring_view s){
    if(!s.contains(L"Ra") && !s.contains(L"ンクの報酬"))return false;
    // A suffix from a split reward description is not a standalone label.
    if(s.contains(L"Rankの報酬")){
        if(!s.starts_with(L"クエストRankは") && !s.starts_with(L"ピュエラピクトゥーラRank"))return true;
    }
    return s.starts_with(L"トRa") || std::ranges::any_of(s,[](wchar_t c){
        return c>=0xc0 && c<=0x24f && c!=L'×' && c!=L'÷';
    });
}
bool cleanUiLine(Block& b,float confidence,Rect view,bool battle){
    auto& s=b.ja;
    if(s.empty() || (s.size()>=3 && s.find_first_not_of(L"Xx")==s.npos))return false;
    if(s==L"房法少女アふマギカ")return false;
    repairLabel(s);
    stripIcon(b);
    if(s==L"パテ" && supportedView(view.w,view.h) && inside(b.box,hudBox(view,2780,1894,3168,2020)))s=L"パーティ";
    if(s==L"体攻撃" || malformedRank(s))return false;
    if(s==L"1将写" || s==L"リア付与" || s==L"ア付与")return false;
    if((s==L"パリア" || s==L"宮バリア") && supportedView(view.w,view.h) &&
       inside(b.box,hudBox(view,3460,1240,3720,1360)))s=L"バリア";
    if(protectedCommand(s))return true;
    if(s.size()>=4 && s.front()>=0x3400 && s.front()<=0x9fff){
        auto end=s.find_first_not_of(s.front());
        if(end==s.npos || (end>=4 && s.find_first_not_of(L"…・.。 ",end)==s.npos))return false;
    }
    auto latin=[](wchar_t c){return (c>=L'A' && c<=L'Z') || (c>=L'a' && c<=L'z');};
    auto phonetic=[](wchar_t c){return kana(c) || c==L'ー';};
    if(s.size()==3 && latin(s[0]) && phonetic(s[1]) && latin(s[2]))return false;
    if(s.size()<=5)for(size_t i=1;i+1<s.size();++i)
        if(latin(s[i]) && phonetic(s[i-1]) && phonetic(s[i+1]))return false;
    if(battle && view.w && b.box.h*1000>view.h*65 && inside(b.box,Roi{0,.24,1.,.54}.pixels(view)))return false;
    if(s.size()<=2 && confidence<.92f){
        auto r=b.box;
        bool square=r.h>0 && 100*r.w>=65*r.h && 100*r.w<=155*r.h;
        bool ideographs=std::ranges::all_of(s,[](auto c){return c>=0x3400 && c<=0x9fff;});
        if(square && ideographs)return false;
        if(battle && view.w && confidence<.88f && inside(r,Roi{.12,.25,.57,.46}.pixels(view)))return false;
    }
    if(s.starts_with(L"路") && s.find_first_not_of(L"0123456789,",1)==s.npos)return false;
    if(s.contains(L'灶') || (confidence<.65f && s.size()<=6 && std::ranges::all_of(s,[](auto c){return c>=0x4e00 && c<=0x9fff;})))return false;
    return true;
}
namespace {
void fitAction(Block& b,Rect view){
    auto r=b.box;
    if(!actionBanner(r,view) || b.ja.contains(L'\n') || !japanese(b.ja))return;
    // Centers of the attack, ultimate and battle-skill rings. Every
    // element uses the same prefix cell, including monochrome status icons.
    int y=MulDiv(r.y+r.h/2-view.y,2160,view.h);
    int center=y<1360?3554:y<1450?3244:3164;
    if(abs(MulDiv(r.x+r.w/2-view.x,3840,view.w)-center)>138)return;
    if((b.ja==L"パリ" || b.ja==L"バリ") && y<1360){
        b.ja=L"バリア";
        b.box=hudBox(view,3499,1272,3680,1344);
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
        int iconEnd=view.x+MulDiv(center+16-int(label.size())*28,view.w,3840);
        if(r.x<iconEnd && r.right()>iconEnd+r.h)b.ja=label;
        break;
    }
    int width=0;
    for(wchar_t c:b.ja)width+=c<128?41:56;
    if(width>480)return;
    int left=view.x+MulDiv(center+32-width/2,view.w,3840);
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
    for(std::wstring_view start:{L"もう何も恐くない",L"戦う使命を課された者たち",L"ふたりきりの病室で"}){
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
    inset(b,v.x+MulDiv(176,v.w,3840));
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
    for(std::wstring_view item:{L"A-Qチップ",L"エンハンスグロウ"}){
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
        int half=std::max(2,MulDiv(30,v.h,2160)),right=b.box.right();
        for(int x=b.box.x;x<v.x+MulDiv(924,v.w,3840);++x){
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
void homeCaptions(Blocks& rows,Rect v){
    static constexpr std::wstring_view noise[]{
        L"レイ",L"ヨッ",L"ョッフ",L"プレ",L"まどか人で力",L"まどか半力",L"まどがん半力",L"迎8",L"ガチ",
        L"ほどかマキカ",L"ほどかマギカ",L"まどかマキカ"
    };
    auto logo=hudBox(v,2880,455,3560,686);
    auto snsLogo=Roi{.035,.12,.22,.10}.pixels(v);
    bool hasSns=std::ranges::any_of(rows,[](const Block& b){return b.ja.contains(L"公式SNS");});
    auto center=hudBox(v,620,858,3210,1230);
    std::erase_if(rows,[&](const Block& b){
        if(inside(b.box,logo) || std::ranges::find(noise,b.ja)!=std::end(noise))return true;
        if(hasSns && inside(b.box,snsLogo) && !b.ja.contains(L"公式SNS"))return true;
        // The unlock text can remain faintly detectable after its panel
        // is gone. A fresh Home pass must never resurrect it.
        return inside(b.box,center) && (b.ja.contains(L"メインクエスト") || b.ja.contains(L"個目") ||
               b.ja.contains(L"記憶の窓") || b.ja.contains(L"解放") || b.box.w>v.w/4);
    });
    for(auto& b:rows){
        countdown(b);
        if((b.ja==L"ころの器" || b.ja==L"こころの器") &&
           inside(b.box,hudBox(v,3190,1400,3540,1550))){
            b.ja=L"こころの器";
            b.ko=L"마음의 그릇";
            b.box=hudBox(v,3242,1448,3480,1508);
            b.lines={b.box};
            b.clipped=true;
        }
        if(b.ja==L"限定キオクピックアッ")b.ja+=L'プ';
        if(b.ja.starts_with(L"3章スタ") && inside(b.box,hudBox(v,2770,670,3600,890))){
            b.ja=L"3章スタート";
            // OCR can stop at タ on the translucent chapter link.
            if(inside(b.box,hudBox(v,2990,710,3440,810))){
                b.box=united(b.box,hudBox(v,3020,724,3420,797));
                b.lines={b.box};
                b.clipped=true;
            }
        }
        if(!b.ja.ends_with(L"受取") || b.ja.find_first_not_of(L"F日 ")!=b.ja.size()-2)continue;
        b.ja=L"受取";b.ko=L"수령";b.clipped=true;
        inset(b,b.box.right()-MulDiv(123,v.w,3840));
    }
}
void corridorCaptions(const Frame& f,Rect v,Blocks& rows){
    auto counter=hudBox(v,0,0,966,182);
    std::erase_if(rows,[&](const Block& b){
        return inside(b.box,counter) && b.ja.contains(L'/') && iswdigit(b.ja.back());
    });
    for(auto& b:rows){
        if(inside(b.box,pickupBand.pixels(v)))pickup(f,b,v);
        if(inside(b.box,pathBubble.pixels(v))){
            std::replace(b.ja.begin(),b.ja.end(),L'·',L'・');
            if(b.ja.ends_with(L"感じる・・"))b.ja+=L'・';
        }
    }
}
void resultCaptions(const Frame& f,Rect v,Blocks& rows,RewardPanel panel){
    auto column=hudBox(v,852,562,2880,1210);
    for(auto& b:rows){
        if(b.ja.starts_with(L"記憶の光") && inside(b.box,column) && b.box.x<v.x+v.w*3/10){
            inset(b,v.x+MulDiv(1008,v.w,3840));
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
            if(suffix!=Str::npos && b.ja.starts_with(L"戦う使命を課された者たち"))b.ja.resize(suffix);
        }
        bool memory=b.ja.contains(L"戦う使命") || b.ja.contains(L"もう何も恐くない") ||
                    b.ja.contains(L"ふたりきりの病室で");
        if(memory && inside(b.box,pickupBand.pixels(v)))pickup(f,b,v);
        if(!inside(b.box,column))continue;
        if(panel!=RewardPanel::Result && !(memory && b.box.x<v.x+v.w*3/10))continue;
        bool heading=b.ja.contains(L"記憶の光");
        if(!heading)rewardText(b.ja);
        inset(b,v.x+MulDiv(heading?1008:1070,v.w,3840));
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
    if(abs(MulDiv(r.x+r.w/2-v.x,3840,v.w)-cx)>70 ||
       abs(MulDiv(r.y+r.h/2-v.y,2160,v.h)-cy)>17)return;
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
        if(b.ja==L"戦闘ス" && inside(b.box,hudBox(v,3340,1540,3820,1850)))b.ja=L"戦闘スキル";
        fitAction(b,v);
    }
}
}
void finishUi(const Frame& f,Rect v,Blocks& rows,bool skills){
    auto layout=guideLayout(f,v);
    if(!skills){
        auto front=foreground(f,v);
        auto navBand=hudBox(v,80,1860,3780,2040);
        int navHits=0;
        bool shopEvidence=false;
        for(const auto& b:rows){
            if(inside(b.box,navBand)){
                navHits+=b.ja==L"光の間" || b.ja==L"ユニオン" || b.ja==L"プレイヤーマッチ" ||
                         b.ja==L"ショップ" || b.ja==L"ガチャ" || b.ja==L"パーティ" || b.ja==L"クエスト";
                shopEvidence|=b.ja.contains(L"利用規約") || b.ja.contains(L"特商法") || b.ja.contains(L"資金決済法");
            }
            shopEvidence|=inside(b.box,hudBox(v,900,540,3140,1200)) &&
                          (b.ja.contains(L"時間限定") || b.ja.contains(L"販売期間"));
        }
        bool homeNav=!front.bounds.w && !front.close && !shopEvidence && navHits>=2 &&
                     std::ranges::any_of(rows,[&](const Block& b){return b.ja==L"光の間" && inside(b.box,navBand);});
        if((layout==GuideLayout::Home || homeNav) && !front.bounds.w && !shopEvidence)homeCaptions(rows,v);
        else if(layout==GuideLayout::Corridor && !front.toast)corridorCaptions(f,v,rows);
        else if(SceneRouter::anchors(f,v)==SceneKind::BattleCommand)battleCaptions(f,rows,v,layout);
        else resultCaptions(f,v,rows,front.reward);
    }
    applyHudCaptions(f,v,rows,skills);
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
void filterForeground(const Frame& f,Rect view,Blocks& lines){
    // The event logo is embedded in the illustration. Keep ordinary
    // mentions of the series and the chapter link below it translatable,
    // and never erase the Mission screen's left sidebar tabs.
    auto logo=Roi{.02,.35,.21,.15}.pixels(view);
    bool missionHeader=std::ranges::any_of(lines,[&](const Block& b){
        return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(L"ミッション");
    });
    bool event=!missionHeader && std::ranges::any_of(lines,[](const Block& b){
        return b.ja.size()<=14 &&
               (b.ja.contains(L"イベントクエスト") || b.ja.contains(L"ストーリーイベント") ||
                b.ja.contains(L"イベント報酬"));
    });
    std::erase_if(lines,[&](const Block& b){
        return inside(b.box,logo) && (event || b.ja.contains(L"そらな") || b.ja.contains(L"少女マギ"));
    });
    // On the Main Quest carousel, keep all stylized series logos (left,
    // center, right) uncovered and emit a small non-erasing subtitle below
    // the selected center series when identifiable from subtext/OCR.
    bool mainQuest=std::ranges::any_of(lines,[&](const Block& b){
        return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(L"メインクエスト");
    });
    if(mainQuest){
        auto centerLogo=Roi{.24,.18,.52,.28}.pixels(view);
        Str probe;
        for(const auto& b:lines){
            if(!inside(b.box,centerLogo))continue;
            for(wchar_t c:b.ja)probe+=towlower(c);
            probe+=L' ';
        }
        auto seriesTitle=[&](std::wstring_view p)->const wchar_t*{
            auto token=[&](std::wstring_view word){
                auto alnum=[](wchar_t c){return (c>=L'a' && c<=L'z') || (c>=L'0' && c<=L'9');};
                for(auto i=p.find(word);i!=p.npos;i=p.find(word,i+1)){
                    auto end=i+word.size();
                    if((!i || !alnum(p[i-1])) && (end==p.size() || !alnum(p[end])))return true;
                }
                return false;
            };
            if(token(L"sorana") || token(L"our fates") || p.contains(L"そらな"))
                return L"마법소녀 소라나☆마기카";
            if(token(L"oriko") || p.contains(L"おりこ"))
                return L"마법소녀 오리코☆마기카";
            if(token(L"magia record") || (token(L"side story") && token(L"madoka")) || p.contains(L"マギアレコード"))
                return L"마기아 레코드";
            if(token(L"scene 0") || token(L"scene0") || p.contains(L"シーン0"))
                return L"마법소녀 마도카☆마기카 Scene 0";
            if(token(L"wraith") || p.contains(L"魔獣"))
                return L"마법소녀 마도카☆마기카 [마수편]";
            if(token(L"rebellion") || p.contains(L"叛逆"))
                return L"마법소녀 마도카☆마기카 [신편] 반역의 이야기";
            if(token(L"kazumi") || p.contains(L"かずみ"))
                return L"마법소녀 카즈미☆마기카";
            if(((token(L"tart") || token(L"darc")) && (token(L"magica") || token(L"puella"))) || p.contains(L"たると"))
                return L"마법소녀 타르트☆마기카";
            if(token(L"suzune") || p.contains(L"すずね"))
                return L"마법소녀 스즈네☆마기카";
            if(token(L"madoka") || p.contains(L"まどか"))
                return L"마법소녀 마도카☆마기카";
            return nullptr;
        };
        const wchar_t* koTitle=seriesTitle(probe);
        auto ornament=Roi{.43,.47,.14,.14}.pixels(view);
        auto carousel=Roi{0.,.18,1.,.28}.pixels(view);
        std::erase_if(lines,[&](const auto& b){
            return !b.noErase && (inside(b.box,carousel) ||
                   (!protectedCommand(b.ja) && inside(b.box,ornament) && b.ja.size()<=2));
        });
        if(koTitle && std::ranges::none_of(lines,&Block::noErase)){
            auto sub=hudBox(view,1280,936,2560,1004);
            Block badge{3,sub,koTitle,koTitle,{sub},true,false,true};
            badge.noErase=true;
            lines.push_back(std::move(badge));
        }
    }
    // A party card remains visible under the translucent formation menu.
    // Reject a detector box crossing its left divider, never either side alone.
    bool dropdown=std::ranges::any_of(lines,[](const Block& b){return b.ja.contains(L"編成プリセット");}) &&
                  std::ranges::any_of(lines,[](const Block& b){return b.ja.contains(L"自動編成");});
    if(dropdown){
        int divider=view.x+MulDiv(2890,view.w,3840);
        std::erase_if(lines,[&](const Block& b){
            return b.box.x<divider-view.w/32 && b.box.right()>divider+view.w/32 &&
                   inside(b.box,hudBox(view,2000,200,3700,1510));
        });
    }
    auto modal=foreground(f,view);
    if(!modal.toast && guideLayout(f,view)==GuideLayout::Corridor)return;
    if(modal.bounds.w){
        std::erase_if(lines,[&](const Block& b){
            // The top of the notice crop grazes the dim Home countdown.
            if(modal.toast && b.ja.starts_with(L"あと") && b.ja.ends_with(L"日"))return true;
            if(modal.toast && modal.reward!=RewardPanel::None && inside(b.box,stoneBand.pixels(view)))return false;
            return !inside(b.box,modal.bounds) && (modal.toast || !guideRow(b.box,view));
        });
        return;
    }
    if(view.w<320 || view.h<180)return;
    if(gachaMenu(f,view))return;
    if(auto active=f.dualBubble(view);active.w){
        std::erase_if(lines,[&](auto& b){return !guideRow(b.box,view) && !inside(b.box,active);});
        return;
    }
    // Compare matching dialogue surfaces, never two arbitrary labels on a menu.
    auto left=Roi{.112,.15,.16,.105}.pixels(view),right=Roi{.708,.15,.16,.105}.pixels(view);
    int a=mean(f,left),b=mean(f,right);
    if(std::max(a,b)<195 || std::min(a,b)*100>=std::max(a,b)*72 || !f.speechPanel(view).w)return;
    // An unreadable active side must not resurrect the inactive speaker.
    auto dim=Roi{a<b?.03:.64,.108,.33,.19}.pixels(view);
    std::erase_if(lines,[&](auto& line){return inside(line.box,dim);});
}
// The power value and the party number share a baseline. Never cover
// the power value when the recognizer returns both in one box.
static void partyCaption(Block& b, Rect view) {
    auto& text=b.ja;
    if(text.empty())return;
    const size_t last=text.find_last_not_of(L"0123456789");
    if(last==Str::npos || last+1==text.size())return;
    std::wstring_view prefix(text.data(),last+1);
    while(prefix.ends_with(L' ') || prefix.ends_with(L'　'))prefix.remove_suffix(1);
    if(!prefix.ends_with(L"Party") && !prefix.ends_with(L"パーティ"))return;
    Str number=text.substr(last+1);
    auto& r=b.box;
    int start=0;
    if(inside(r,Roi{.39,.40,.16,.07}.pixels(view)))start=view.x+view.w*468/1000;
    if(inside(r,Roi{.63,.50,.17,.07}.pixels(view)))start=view.x+view.w*714/1000;
    if(!start || r.right()<=start+r.h)return;
    if(r.x<start){r.w=r.right()-start;r.x=start;}
    b.lines={r};
    text=Str(L"パーティ")+number;
    b.ko=Str(L"파티 ")+number;
    b.clipped=true;
}
static void eventBonus(Block& b,Rect view){
    // The E/up-arrow can be read as E, 回, or omitted from the text
    // while still being covered by the OCR rectangle.
    bool icon=b.ja.starts_with(L"回ボーナス") || b.ja.starts_with(L"Eボーナス");
    if(!icon && !b.ja.starts_with(L"ボーナス"))return;
    int left=0;
    if(inside(b.box,hudBox(view,100,1410,800,1510)))left=240;
    if(inside(b.box,hudBox(view,0,1920,3840,2034))){
        for(int x=608;x<3840;x+=936){
            int start=view.x+MulDiv(x,view.w,3840);
            if(abs(b.box.x-start)<=MulDiv(115,view.w,3840)){left=x;break;}
        }
    }
    if(!left)return;
    if(icon)b.ja.erase(0,1);
    if(b.ja.size()>4 && b.ja.ends_with(L'%') && iswdigit(b.ja[4]))b.ja.insert(4,L" ");
    inset(b,view.x+MulDiv(left,view.w,3840));
    b.clipped=true;
}
bool remainingCount(std::wstring_view text){
    if(!text.starts_with(L"残り") || !text.ends_with(L'回'))return false;
    auto number=text.substr(2,text.size()-3);
    return number.find_first_of(L"0123456789０１２３４５６７８９")!=number.npos &&
           number.find_first_not_of(L" 　0123456789０１２３４５６７８９")==number.npos;
}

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
    int reach=MulDiv(extent,3840,view.w);
    return std::clamp(((reach+31)/32)*32+20,128,320);
}
static void alignExchangeRows(const Frame& f,Rect view,Blocks& lines){
    auto has=[&](const Str& text){return std::ranges::find(lines,text,&Block::ja)!=lines.end();};
    if(!has(L"交換所") || !has(L"まとめて交換"))return;
    for(int x:{1968,2706,3446})for(int y:{596,1500}){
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
static void headerArrowCaption(Block& b,Rect view){
    // Every menu header places a fixed back arrow ([↩], x=1.7..4.7%) and
    // vertical divider (|, x=5.8%) before the page title (x>=6.8%).
    if(b.box.y>=view.y+view.h*8/100 || b.box.bottom()>view.y+view.h*10/100)return;
    int divider=view.x+MulDiv(246,view.w,3840); // 6.4%
    int arrowEnd=view.x+MulDiv(192,view.w,3840); // 5.0%
    // A clean box can still feather left across the rule on a light page.
    if(b.box.x>divider+view.w/80 || b.box.right()<=divider+view.w/64)return;
    if(b.box.x<arrowEnd && b.ja.size()>=3 && std::wstring_view(L"らつうっコユりち").contains(b.ja.front())){
        auto rest=b.ja.substr(1);
        if(!knownUiTerm(b.ja) && (knownUiTerm(rest) || rest==L"メインクエスト" || rest==L"ミッション" ||
           rest==L"スクラッチ" || rest==L"ガチャ" || rest==L"交換所"))
            b.ja=std::move(rest);
    }
    inset(b,divider);
    b.clipped=true;
}
static void questRowCaption(Block& b,Rect view,bool questPanel){
    if(!questPanel)return;
    // Protect the left crossed-swords icon on 推奨 / パーティ and separate
    // 推奨属性 right of the vertical | divider (matching partyCaption below).
    int swordEnd=view.x+MulDiv(2085,view.w,3840); // 54.3%
    int rightCol=view.x+MulDiv(2742,view.w,3840); // 71.4%
    if(b.ja==L"推奨" && inside(b.box,Roi{.50,.39,.10,.08}.pixels(view))){
        inset(b,swordEnd);
        b.clipped=true;
        return;
    }
    if(b.ja==L"パーティ" && inside(b.box,Roi{.50,.49,.13,.08}.pixels(view))){
        inset(b,swordEnd);
        b.clipped=true;
        return;
    }
    if(b.ja.ends_with(L"推奨属性") && inside(b.box,Roi{.62,.39,.19,.08}.pixels(view))){
        b.ja=L"推奨属性";
        b.ko=L"추천 속성";
        if(b.box.x<rightCol)inset(b,rightCol);
        b.clipped=b.singleLine=true;
    }
}
static bool standaloneRow(const Block& b){
    const auto& s=b.ja;
    return b.singleLine || remainingCount(s) || s==L"必殺技" || s.ends_with(L"付与") ||
           s.starts_with(L"条件パーティ") || s==L"スキップ" || s==L"ボーナス一覧" ||
           s==L"挑戦" || s==L"1回引く" || s==L"10回引く" || s.contains(L"確定") ||
           s.ends_with(L"獲得まで") || (s.starts_with(L"あと") && (s.ends_with(L"時間") || s.ends_with(L"日")));
}
void arrangeUi(const Frame& f,Rect view,Blocks& lines){
    filterForeground(f,view,lines);
    // Only the inventory ornament is a false digit. Quantities elsewhere are real.
    const bool inventory=std::ranges::find(lines,L"入手順",&Block::ja)!=lines.end();
    const bool mission=std::ranges::any_of(lines,[&](const Block& b){
        return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(L"ミッション");
    });
    const bool questPanel=std::ranges::any_of(lines,[&](const Block& b){
        return b.ja==L"編成" && inside(b.box,Roi{.86,.48,.12,.09}.pixels(view));
    }) || std::ranges::any_of(lines,[&](const Block& b){
        return b.ja==L"挑戦" && inside(b.box,Roi{.75,.79,.22,.10}.pixels(view));
    });
    auto tab=Roi{.02,.11,.16,.09}.pixels(view);
    auto chapter=hudBox(view,160,1040,740,1260);
    for(auto& b:lines){
        if(inside(b.box,chapter) && b.ja.starts_with(L"3章スタ")){
            b.ja=L"3章スタート";
            // Both links have a chevron immediately after the sixth glyph.
            b.box=b.box.y+b.box.h/2<view.y+view.h*53/100?hudBox(view,248,1070,581,1138):
                                                          hudBox(view,248,1166,581,1234);
            b.lines={b.box};
            b.clipped=true;
        }
        headerArrowCaption(b,view);
        questRowCaption(b,view,questPanel);
        if(mission && b.box.x<view.x+view.w*45/1000 && b.box.right()>view.x+view.w*8/100 &&
           b.box.y>=view.y+view.h*12/100 && b.box.bottom()<=view.y+view.h*86/100){
            // Selected left-sidebar tab includes the glowing diamond star (x=1.8..4.8%).
            inset(b,view.x+MulDiv(192,view.w,3840));
            b.clipped=true;
        }
        eventBonus(b,view);
        partyCaption(b,view);
        if(!inside(b.box,tab) || !b.ja.ends_with(L"キオク"))continue;
        auto digits=b.ja.find_first_not_of(L"0123456789");
        if((digits!=1 && !(inventory && digits==2)) || b.ja.size()!=digits+3)continue;
        int inset=b.box.w/int(b.ja.size());
        b.box.x+=inset;b.box.w-=inset;b.lines={b.box};b.ja.erase(0,digits);
    }
    // A centered dot can split a long katakana skill into two detections.
    // Limit this repair to a single name column, before vertical pairing.
    for(auto& a:lines){
        if(!a.ko.empty() || a.ja.empty() || !a.ja.contains(L'・') || !kana(a.ja.back()))continue;
        for(auto& b:lines){
            if(!b.ko.empty() || b.ja.empty() || !std::ranges::all_of(b.ja,[](auto c){return c>=L'ァ' && c<=L'ー';}))continue;
            int gap=b.box.x-a.box.right(),h=std::max(a.box.h,b.box.h);
            if(gap<0 || gap>h || abs(a.box.y-b.box.y)>h/4 || b.box.right()-a.box.x>view.w/5)continue;
            auto joined=a.ja+L"・"+b.ja;
            if(!knownUiTerm(joined))continue;
            a.ja=std::move(joined);a.box=united(a.box,b.box);a.lines={a.box};b.ja.clear();break;
        }
    }
    std::ranges::sort(lines,{},[](auto& b){return std::pair{b.box.y+b.box.h/2,b.box.x};});
    // The translucent banner can fuse adjacent detection rows. Lay out the
    // whole description together while retaining its per-line erasure masks.
    if(gachaMenu(f,view)){
        auto band=bannerBody.pixels(view);
        Block description{3,{},L"",L""};
        for(auto& row:lines){
            // A lone kanji in the PU badge fails the ordinary UI-language
            // filter. Keep it independent of the description and its mask.
            if(row.ja.starts_with(L"PU率") && row.ja.size()>=5 && row.ja.size()<=7 &&
               (row.ja.ends_with(L'%') || row.ja.ends_with(L'％')) &&
               row.ja.find_first_not_of(L"0123456789",3)==row.ja.size()-1 &&
               inside(row.box,Roi{.71,.407,.13,.068}.pixels(view))){
                row.ko=L"픽업 "+row.ja.substr(3);
                row.clipped=row.singleLine=true;
                continue;
            }
            if(!row.ko.empty() || !japanese(row.ja) || !inside(row.box,band))continue;
            // A bright promo can obscure the beginning of this centered
            // line. Reflect the right edge to cover the missing prefix.
            if(row.ja.starts_with(L"スガチャは封入する")){
                int left=2*(view.x+MulDiv(1395,view.w,1920))-row.box.right();
                if(left<row.box.x && left>=band.x){
                    row.box.w+=row.box.x-left;
                    row.box.x=left;
                    row.ja=L"ボーナ"+row.ja;
                }
            }
            if(!description.ja.empty() && row.ja.size()>3)description.ja+=L'\n';
            description.ja+=row.ja;
            int bottom=std::min(band.bottom(),row.box.bottom());
            row.box.y=std::max(band.y,row.box.y);
            row.box.h=bottom-row.box.y;
            int right=std::min(band.right(),row.box.right());
            row.box.x=std::max(band.x,row.box.x);
            row.box.w=right-row.box.x;
            description.lines.push_back(row.box);
            description.box=description.box.w?united(description.box,row.box):row.box;
            row.ja.clear();
        }
        if(description.box.w){
            description.clipped=true;
            lines.push_back(std::move(description));
        }
    }
    alignExchangeRows(f,view,lines);
    Blocks groups;
    auto hud=SceneRouter::anchors(f,view);
    bool battle=hud==SceneKind::BattleCommand || hud==SceneKind::BattleAction;
    bool corridor=guideLayout(f,view)==GuideLayout::Corridor;
    for(auto& line:lines){
        Rect r=line.box;
        if(line.ja.empty())continue;
        if(!line.ko.empty() || guideRow(r,view)){groups.push_back(std::move(line));continue;}
        if(!cleanUiLine(line,1.f,view,battle))continue;
        if(standaloneRow(line) || (battle && actionBanner(r,view)) || bookCaption(line.ja) ||
           (line.ja.contains(L"戦う使命") || line.ja.contains(L"もう何も恐くない")) ||
           (corridor && inside(r,pickupBand.pixels(view)))){
            if(uiLabel(line.ja))groups.push_back(std::move(line));
            continue;
        }
        r=line.box;
        if(line.lines.empty())line.lines.push_back(r);
        Block* match=nullptr;
        int best=INT_MAX;
        for(auto& g:groups){
            if(!g.ko.empty() || standaloneRow(g))continue;
            auto p=g.lines.back();
            int gap=r.y-p.bottom(),h=std::max(p.h,r.h);
            int dx=abs(r.x-p.x),center=abs(2*(r.x-p.x)+r.w-p.w)/2;
            // A name below a Kioku title can include the outline of its
            // plate. Accept that extra height only for a tightly aligned pair.
            bool card=g.ja.ends_with(L"のキオク") && gap<=0 && center<=h/4 && std::min(p.h,r.h)*5>=h*3;
            if(gap< -h/3 || gap>h/2 || (!card && std::min(p.h,r.h)*3<h*2) || g.lines.size()>=6 ||
                line.ja.starts_with(L"Lv.") || guideRow(p,view))continue;
            bool continuation=tail(g.ja,line.ja);
            if(continuation && dx>h/2)continue;
            bool pair=std::max(p.w,r.w)<view.w/5 && !continuation;
            int offset=pair?std::min(dx,center):dx;
            if(offset>h*2/3 || std::min(r.right(),p.right())<=std::max(r.x,p.x))continue;
            int score=offset+abs(gap);
            if(score<best){best=score;match=&g;}
        }
        bool wrap=match && tail(match->ja,line.ja);
        if(!wrap && (!uiLabel(line.ja) || r.h>r.w*2))continue;
        if(!match){groups.push_back(std::move(line));continue;}
        match->box=united(match->box,r);
        if(!wrap)match->ja+=L'\n';
        match->ja+=line.ja;match->lines.push_back(r);
    }
    for(auto& b:groups)if(b.ko.empty() && !guideRow(b.box,view))recoverTail(f,view,b);
    // Baseline buckets make a row of cards read left to right despite OCR jitter.
    std::ranges::sort(groups,{},[](auto& b){return b.box.y;});
    for(auto first=groups.begin();first!=groups.end();){
        auto end=first+1;
        while(end!=groups.end() && end->box.y-first->box.y<=view.h/90)++end;
        std::sort(first,end,[](auto& a,auto& b){return a.box.x<b.box.x;});first=end;
    }
    lines=std::move(groups);
}
}
