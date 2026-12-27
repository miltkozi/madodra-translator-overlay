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
}
bool cleanUiLine(Block& b,float confidence,Rect view,bool battle){
    auto& s=b.ja;
    if(s.empty() || (s.size()>=3 && s.find_first_not_of(L"Xx")==s.npos))return false;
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
    if(s==L"ャンセル")s=L"キャンセル";
    if(s==L"瓜殺技")s=L"必殺技";
    if(s==L"ćパーテ" || s==L"ćパーティ" || s==L"ムパーテ")s=L"パーティ";
    if(s==L"孤推奨")s=L"推奨";
    if(s==L"がチャ")s=L"ガチャ";
    if(s==L"マギアガチ")s=L"マギアガチャ";
    if(s.size()<=2 && confidence<.92f){
        auto r=b.box;
        bool square=r.h>0 && 100*r.w>=65*r.h && 100*r.w<=155*r.h;
        bool ideographs=std::ranges::all_of(s,[](auto c){return c>=0x3400 && c<=0x9fff;});
        if(square && ideographs)return false;
        if(battle && view.w && confidence<.88f && inside(r,Roi{.12,.25,.57,.46}.pixels(view)))return false;
    }
    if(s.starts_with(L"路") && s.find_first_not_of(L"0123456789,",1)==s.npos)return false;
    if(s.contains(L'灶') || (confidence<.65f && s.size()<=6 && std::ranges::all_of(s,[](auto c){return c>=0x4e00 && c<=0x9fff;})))return false;
    if(s.size()>1 && std::wstring_view(L"スAč路").contains(s.front()) && s.substr(1)==L"パーテイ")s.back()=L'ィ';
    if(s.size()>=2 && ((std::wstring_view(L"Xx滋").contains(s.front()) && s.substr(1)==L"推奨") ||
        (std::wstring_view(L"スAč路").contains(s.front()) && s.substr(1)==L"パーティ") || s==L"+バトル情報" ||
        s==L"☆シールド")){
        int skip=b.box.w/int(s.size());
        b.box.x+=skip;b.box.w-=skip;b.lines={b.box};s.erase(0,1);
    }
    if(s==L"ヘルプ°")s.pop_back();
    if(s==L"わか与ない…" || s==L"わか与ない")s[2]=L'ら';
    if(s==L"単体攻擊" || s==L"通常攻擊")s.back()=L'撃';
    if(s==L"ガ\"チャ")s=L"ガチャ";
    if(s==L"バフノデバフ")s=L"バフ / デバフ";
    if(s==L"AreaBossポイントにフいて")s=L"AreaBossポイントについて";
    if(s.starts_with(L"メインクェスト「"))s[4]=L'エ';
    return true;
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
    auto modal=foreground(f,view);
    if(modal.bounds.w){
        std::erase_if(lines,[&](const Block& b){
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
    for(auto& line:lines){
        Rect r=line.box;
        if(line.ja.empty())continue;
        if(!line.ko.empty() || guideRow(r,view)){groups.push_back(std::move(line));continue;}
        if(!cleanUiLine(line,1.f,view,battle))continue;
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
