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
    auto rest=V(s).substr(1);
    size_t count=0;
    if(V(L"Xx滋孤A").contains(s.front()) && rest==L"推奨")count=1;
    if(V(L"スAč路").contains(s.front()) && (rest==L"パーティ" || rest==L"パーテイ")){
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
bool cleanUiLine(Block& b,float confidence,Rect view,bool battle){
    auto& s=b.ja;
    if(s.empty() || (s.size()>=3 && s.find_first_not_of(L"Xx")==s.npos))return false;
    if(s==L"房法少女アふマギカ")return false;
    repairLabel(s);
    stripIcon(b);
    if(s==L"パテ" && supportedView(view.w,view.h) && inside(b.box,hudBox(view,2780,1894,3168,2020)))s=L"パーティ";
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
        L"レイ",L"ヨッ",L"ョッフ",L"プレ",L"まどか人で力",L"まどか半力",L"まどがん半力",L"迎8",L"ガチ"
    };
    auto logo=hudBox(v,2880,455,3560,686);
    auto center=hudBox(v,620,858,3210,1230);
    std::erase_if(rows,[&](const Block& b){
        if(inside(b.box,logo) || std::ranges::find(noise,b.ja)!=std::end(noise))return true;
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
        if(b.ja.starts_with(L"3章スタ") && inside(b.box,hudBox(v,2770,670,3600,890)))b.ja=L"3章スタート";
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
        if(layout==GuideLayout::Home && !front.bounds.w)homeCaptions(rows,v);
        else if(layout==GuideLayout::Corridor)corridorCaptions(f,v,rows);
        else if(SceneRouter::anchors(f,v)==SceneKind::BattleCommand)battleCaptions(f,rows,v,layout);
        else resultCaptions(f,v,rows,front.reward);
    }
    applyHudCaptions(f,v,rows,skills);
}
void filterForeground(const Frame& f,Rect view,Blocks& lines){
    // The star between the Main Quest logo and MAIN STORY is sometimes
    // detected together with the long decorative rules on either side.
    if(std::ranges::find(lines,L"メインクエスト",&Block::ja)!=lines.end()){
        auto ornament=Roi{.43,.47,.14,.14}.pixels(view);
        std::erase_if(lines,[&](const auto& b){
            return !protectedCommand(b.ja) && ((inside(b.box,ornament) && b.ja.size()<=2) ||
                   (b.box.h>view.h/7 && inside(b.box,Roi{.31,.20,.38,.24}.pixels(view))));
        });
    }
    if(guideLayout(f,view)==GuideLayout::Corridor)return;
    auto modal=foreground(f,view);
    if(modal.bounds.w){
        std::erase_if(lines,[&](const Block& b){
            // The top of the notice crop grazes the dim Home countdown.
            if(modal.toast && b.ja.starts_with(L"あと") && b.ja.ends_with(L"日"))return true;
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
}
void arrangeUi(const Frame& f,Rect view,Blocks& lines){
    filterForeground(f,view,lines);
    // Only the inventory ornament is a false digit. Quantities elsewhere are real.
    const bool inventory=std::ranges::find(lines,L"入手順",&Block::ja)!=lines.end();
    auto tab=Roi{.02,.11,.16,.09}.pixels(view);
    for(auto& b:lines){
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
            if(!row.ko.empty() || !japanese(row.ja) || !inside(row.box,band))continue;
            if(!description.ja.empty() && row.ja.size()>3)description.ja+=L'\n';
            description.ja+=row.ja;
            int right=std::min(band.right(),row.box.right());
            row.box.x=std::max(band.x,row.box.x);
            row.box.w=right-row.box.x;
            description.lines.push_back(row.box);
            description.box=description.box.w?united(description.box,row.box):row.box;
            row.ja.clear();
        }
        if(description.box.w)lines.push_back(std::move(description));
    }
    Blocks groups;
    auto hud=SceneRouter::anchors(f,view);
    bool battle=hud==SceneKind::BattleCommand || hud==SceneKind::BattleAction;
    bool corridor=guideLayout(f,view)==GuideLayout::Corridor;
    for(auto& line:lines){
        Rect r=line.box;
        if(line.ja.empty())continue;
        if(!line.ko.empty() || guideRow(r,view)){groups.push_back(std::move(line));continue;}
        if(!cleanUiLine(line,1.f,view,battle))continue;
        if((battle && actionBanner(r,view)) || bookCaption(line.ja) ||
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
            if(!g.ko.empty())continue;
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
