#include "scene_router.h"
#include "ui_text_detail.h"

namespace md {
using namespace ui_detail;
namespace {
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
