#include "scene_router.h"
#include "ui_text_detail.h"
#include "madodra_text_rules.h"

namespace md {
using namespace ui_detail;
namespace {
bool tail(const Str& a,const Str& b){
    if(scalarCount(a)<2 || b.empty() || !kana(b.front()) || a.ends_with(L"。"))return false;
    return scalarCount(b)==1 || (scalarCount(b)<=4 && b.ends_with(L"。") && (scalarCount(a)>=6 || a.ends_with(L"優し")));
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
    if(inside(r,hud::leftPower.pixels(view)))start=view.x+view.w*468/1000;
    if(inside(r,hud::rightPower.pixels(view)))start=view.x+view.w*714/1000;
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
    if(inside(b.box,hud::leftIcon.pixels(view)))left=240;
    if(inside(b.box,hud::footerIcons.pixels(view))){
        for(int x=608;x<3840;x+=936){
            int start=view.x+scaledInt(x,view.w,3840);
            if(abs(b.box.x-start)<=scaledInt(115,view.w,3840)){left=x;break;}
        }
    }
    if(!left)return;
    if(icon)b.ja.erase(0,1);
    if(b.ja.size()>4 && b.ja.ends_with(L'%') && iswdigit(b.ja[4]))b.ja.insert(4,L" ");
    inset(b,view.x+scaledInt(left,view.w,3840));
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
    int reach=scaledInt(extent,3840,view.w);
    return std::clamp(((reach+31)/32)*32+20,128,320);
}
static void alignExchangeRows(const Frame& f,Rect view,Blocks& lines){
    auto has=[&](const Str& text){return std::ranges::find(lines,text,&Block::ja)!=lines.end();};
    if(!has(L"交換所") || !has(L"まとめて交換"))return;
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
// The thin divider is a low-contrast ridge with quiet pixels on both
// sides. A letter stem is brighter and does not span both outer ends.
static int verticalRule(const Frame& f,Rect search,int low,int high,int required=14){
    int step=std::max(2,search.h/10);
    for(int x=std::max(step,search.x);x<std::min(f.w-step,search.right());++x){
        int hits=0;
        for(int i=0;i<16;++i){
            auto p=f.pixels().data()+size_t(search.y+i*(search.h-1)/15)*f.w+x;
            int rise=luminance(*p)-std::max(luminance(p[-step]),luminance(p[step]));
            hits+=rise>=low && rise<=high;
        }
        if(hits>=required)return x;
    }
    return 0;
}
static bool returnHeader(std::wstring_view text){
    return textRules::matches(text,textRules::returnHeaders);
}
static void headerArrowCaption(const Frame& f,Block& b,Rect view){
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
        int hollow=luminance(f.pixels()[size_t(view.y+scaledInt(98,view.h,2160))*f.w+view.x+scaledInt(145,view.w,3840)]);
        if(peak>hollow+32)rule=view.x+scaledInt(228,view.w,3840);
    }
    int divider=rule?rule+scaledInt(21,view.w,3840):b.box.x;
    int arrowEnd=view.x+scaledInt(192,view.w,3840); // 5.0%
    // A clean box can still feather left across the rule on a light page.
    if(b.box.x>divider+view.w/80 || b.box.right()<=divider+view.w/64)return;
    if(b.box.x<arrowEnd && b.ja.size()>=3 && std::wstring_view(L"らつうっコユりち").contains(b.ja.front())){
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
static void statCaption(Block& b,Rect v){
    int left=0;
    if(inside(b.box,hud::statIconLeft.pixels(v)))left=414;
    if(inside(b.box,hud::statIconRight.pixels(v)))left=2474;
    if(!left || b.box.x>v.x+scaledInt(left+36,v.w,3840))return;
    for(std::wstring_view name:{L"攻撃力",L"防御力",L"クリティカル率",L"クリティカルダメージ",L"スピード"}){
        if(!b.ja.ends_with(name) || b.ja.size()>name.size()+1)continue;
        // On the detail page the outgoing menu's ま can bleed through
        // the sword column. Only that overlap and the boxed icon read 回
        // may lose a prefix. A lexical modifier such as 総 is significant.
        if(b.ja.size()!=name.size() && b.ja.front()!=L'回' &&
           !(left==2474 && b.ja==L"ま攻撃力" && b.box.x<v.x+scaledInt(2400,v.w,3840)))continue;
        b.ja=name;
        inset(b,v.x+scaledInt(left,v.w,3840));
        b.singleLine=b.clipped=true;
        return;
    }
}
static bool recommendation(const Block& b,Rect view){
    return b.ja.starts_with(L"推奨") && b.ja.find_first_of(L"0123456789")!=Str::npos &&
           b.ja.find_first_not_of(L" 　0123456789,～~",2)==Str::npos &&
           inside(b.box,hud::questCards.pixels(view));
}
static bool carouselLayout(const Blocks& rows,Rect view){
    bool left=false,right=false;
    for(const auto& b:rows){
        if(b.ja.ends_with(L"メインクエスト") && inside(b.box,hud::questHeader.pixels(view)))return true;
        // Both recommendations flank the centre of a card at a fixed
        // separation, even as the header disappears during the slide.
        if(!recommendation(b,view))continue;
        left|=inside(b.box,hud::questLeft.pixels(view));
        right|=inside(b.box,hud::questRight.pixels(view));
    }
    return left && right;
}
// Centered quests draw separate short rules. Sample only the central
// portion of this row, even when OCR padding exceeds the rule height.
static int questStatRule(const Frame& f,Rect v,Rect row){
    auto search=hudBox(v,1758,850,1806,1210);
    search.h=std::min(row.h,scaledInt(60,v.h,2160));
    search.y=row.y+(row.h-search.h)/2;
    if(search.h<2 || search.y<0 || search.bottom()>f.h)return 0;
    return verticalRule(f,search,16,180,12);
}
static int questDivider(const Frame& f,Rect v,const Blocks& rows){
    if(!supportedView(v.w,v.h))return 0;
    // The centered Rank dialog has two short divider segments in the
    // same column, well to the left of the sliding party panel.
    bool rank=std::ranges::any_of(rows,[&](const Block& b){
        return b.ja.contains(L"クエストRank") && inside(b.box,hudBox(v,1430,230,2420,455));
    });
    if(rank){
        int a=verticalRule(f,hudBox(v,1758,886,1806,953),16,180,11);
        int b=verticalRule(f,hudBox(v,1758,1097,1806,1160),16,180,11);
        if(a && b && abs(a-b)<=std::max(2,v.w/600))return std::max(a,b);
    }
    // Rankless quests have only one rule. Follow the detected party
    // baseline instead of requiring the two fixed Rank-dialog heights.
    for(const auto& b:rows){
        if(!b.ja.contains(L"パーティ") || !inside(b.box,hudBox(v,1490,850,2200,1210)))continue;
        int rule=questStatRule(f,v,b.box);
        if(rule && b.box.right()>rule)return rule;
    }
    bool anchored=false;
    int power=0,party=0,condition=0;
    for(const auto& b:rows){
        anchored|=(b.ja==L"編成" && inside(b.box,hud::formationButton.pixels(v))) ||
                  (b.ja==L"挑戦" && inside(b.box,hud::challengeButton.pixels(v)));
        if(b.ja==L"推奨" && inside(b.box,hud::recommendedPower.pixels(v)))power=b.box.x;
        if(b.ja==L"パーティ" && inside(b.box,hud::partyLabel.pixels(v)))party=b.box.x;
        if((b.ja==L"条件" || b.ja.starts_with(L"条件パーティ")) &&
           inside(b.box,hud::questCondition.pixels(v)))condition=b.box.x;
    }
    // During entry the buttons are still off-screen. The aligned power
    // rows and condition travel together, including the numeric column.
    bool aligned=power && party && abs(power-party)<=v.w/80;
    if(!anchored && !(aligned && condition && abs(condition-power-scaledInt(104,v.w,3840))<=v.w/60))return 0;
    const auto panel=hud::questDivider.pixels(v);
    auto search=panel;
    int expected=v.x+scaledInt(2726,v.w,3840);
    if(aligned || condition){
        expected=condition?condition+scaledInt(624,v.w,3840):power+scaledInt(726,v.w,3840);
        int range=std::max(2,v.w/96);
        search.x=expected-range;
        search.w=range*2+1;
    }
    auto locate=[&](Rect area){return verticalRule(f,area,std::clamp(v.w/40,6,32),180,v.w<640?9:14);};
    int rule=locate(search);
    // A clean detection starts after the swords, unlike an icon-inclusive
    // one. Search the physical panel before trusting a derived offset.
    if(!rule && search!=panel)rule=locate(panel);
    // Offsets refer to the centre of the four-pixel rule. At subpixel
    // widths protect the whole detected column on the numeric side.
    return rule?rule+std::max(1,scaledInt(2,v.w,3840)):expected;
}
static void questRowCaption(const Frame& f,Block& b,Rect view,int divider,bool carousel){
    // A carousel recommendation precedes an icon and a native numeric value.
    if(carousel && recommendation(b,view)){
        b.ja=L"推奨";
        b.box.w=std::min(b.box.w,scaledInt(156,view.w,3840));
        b.lines={b.box};
        b.singleLine=b.clipped=true;
    }
    if(divider && divider<view.x+view.w/2){
        if(guideRow(b.box,view) || b.lines.size()>1 || b.ja.contains(L'\n'))return;
        if((b.ja==L"ドロップ報酬" || b.ja==L"初回報酬" || b.ja==L"編成") &&
           inside(b.box,hudBox(view,970,275,2850,1250))){
            b.inkHeight=scaledInt(b.ja==L"編成"?58:52,view.h,2160);
            b.singleLine=true;
            return;
        }
        bool stats=inside(b.box,hudBox(view,1080,740,2120,1210));
        auto first=b.ja.find_first_not_of(L" 　");
        bool numbered=first!=Str::npos && std::wstring_view(L"0123456789０１２３４５６７８９").contains(b.ja[first]);
        if(stats && b.box.right()>divider && (b.box.x<divider || numbered)){
            const int rule=questStatRule(f,view,b.box);
            if(!rule || abs(rule-divider)>std::max(2,view.w/600))return;
            auto pos=b.ja.find(L"パーティ");
            if(b.ja.ends_with(L"推奨属性")){
                b.ja=L"推奨属性";
                b.ko=L"추천 속성";
            }else if(pos!=Str::npos && b.ja.find_first_not_of(L" 　0123456789０１２３４５６７８９",pos+4)==Str::npos){
                auto number=trim(b.ja.substr(pos+4));
                b.ja=L"パーティ"+number;
                b.ko=L"파티"+number;
            }else return;
            inset(b,rule+scaledInt(16,view.w,3840));
            b.clipped=true;
            b.ruby.clear();
            b.inkHeight=scaledInt(46,view.h,2160);
            b.singleLine=true;
        }
        return;
    }
    if(!divider || !inside(b.box,hud::questLabels.pixels(view)))return;
    const int rightCol=divider+scaledInt(20,view.w,3840);
    if(b.ja==L"推奨" || b.ja==L"パーティ"){
        inset(b,divider-scaledInt(642,view.w,3840));
        b.clipped=b.singleLine=true;
    }else if(b.ja.ends_with(L"推奨属性")){
        b.ja=L"推奨属性";
        b.ko=L"추천 속성";
        inset(b,rightCol);
        b.clipped=b.singleLine=true;
    }else if(b.ja.contains(L"パーティ") && b.box.right()>rightCol){
        inset(b,rightCol);
        b.clipped=b.singleLine=true;
    }
}
// Floating status tags also appear while the action keys are changing.
// Look for a repeated phonetic run and a colored badge embedded between
// the letters. Leave the whole composite native when the tags collide.
static bool rejectOrFitStatus(const Frame& f,Block& b){
    auto text=std::wstring_view(b.ja);
    auto r=b.box;
    if(!(text.ends_with(L"UP") || text.ends_with(L"DOWN")) || !japanese(text) || r.w<=3*r.h || r.h<8 ||
       r.x<0 || r.y<0 || r.right()>f.w || r.bottom()>f.h)return false;
    bool repeat=false;
    for(size_t i=0;i+4<=text.size();++i){
        auto run=text.substr(i,2);
        if(!std::ranges::all_of(run,[](wchar_t c){return c>=L'ァ' && c<=L'ー';}))continue;
        // The intervening badge may itself be decoded as one or two glyphs.
        for(size_t step=2;step<=4 && i+step+2<=text.size();++step)
            if(run==text.substr(i+step,2))repeat=true;
    }
    auto pixels=f.pixels().data();
    auto coloredColumn=[&](int x){
        int colored=0;
        for(int y=r.y;y<r.bottom();++y){
            auto p=pixels[size_t(y)*f.w+x];
            int red=p>>16&255,green=p>>8&255,blue=p&255;
            colored+=std::max(red,blue)>145 && green>90 && abs(red-blue)>55;
        }
        return colored;
    };
    int leading=0;
    for(int x=std::max(0,r.x-r.h);x<r.x;++x)leading+=coloredColumn(x);
    bool hasLeading=leading>r.h*r.h/8;
    // At small sizes two effects may collapse into a mixed-script stem
    // with no repeated kana. Require both badges and a measured low
    // confidence. UP/DOWN itself is never evidence of a mixed stem.
    auto stem=text.substr(0,text.size()-(text.ends_with(L"UP")?2:4));
    bool mixed=hasLeading && b.confidence>0 && b.confidence<.8f &&
               std::ranges::any_of(stem,[](wchar_t c){return (c>=L'A' && c<=L'Z') || (c>=L'a' && c<=L'z');});
    if((repeat || mixed) && r.w>5*r.h){
        // Look for an icon-sized peak in saturation between quieter
        // columns. A uniform colored panel is not evidence of overlap.
        int span=r.h/2;
        std::vector<int> sums(r.w+1);
        for(int i=0;i<r.w;++i)sums[i+1]=sums[i]+coloredColumn(r.x+i);
        auto band=[&](int i){return sums[i+span]-sums[i];};
        for(int i=span;i+2*span<=r.w;++i){
            int peak=band(i);
            if(peak*4>=span*r.h && peak>2*std::max(band(i-span),band(i+span)))return true;
        }
    }
    if(!hasLeading)return false;

    // Only the continuous band of neutral letters through the middle
    // belongs to this effect. A detached bright arc below is a character
    // emblem. Confine both erasure and layout to the measured lettering.
    int left=r.right(),right=r.x;
    auto letters=[&](int y){
        int first=r.right(),end=r.x,count=0;
        for(int x=r.x;x<r.right();++x){
            auto p=pixels[size_t(y)*f.w+x];
            int red=p>>16&255,green=p>>8&255,blue=p&255;
            if(std::min({red,green,blue})<=202 || abs(red-blue)>42)continue;
            first=std::min(first,x);end=x+1;++count;
        }
        if(count<std::max(1,r.w/100))return false;
        left=std::min(left,first);right=std::max(right,end);
        return true;
    };
    int top=r.y+r.h/2,bottom=top;
    while(top>r.y && letters(top-1))--top;
    while(bottom<r.bottom() && letters(bottom))++bottom;
    if(bottom-top<r.h/3 || right-left<r.w*3/4)return false;
    int pad=std::max(1,r.h/16);
    left=std::max(r.x,left-pad);right=std::min(r.right(),right+pad);
    top=std::max(r.y,top-pad);bottom=std::min(r.bottom(),bottom+pad);
    b.box={left,top,right-left,bottom-top};
    b.lines={b.box};
    b.singleLine=b.clipped=true;
    // If another badge touches the last letter, stop its erasure mask
    // at the badge's horizontal black rim. Keep one text layout.
    for(int y=bottom-r.h/6;y<bottom;++y){
        auto line=pixels+size_t(y)*f.w;
        int x=right;
        while(x>left && luminance(line[x-1])<45)--x;
        if(right-x<r.h/8 || right-x>r.h || right+pad>=f.w || luminance(line[right+pad])>=45)continue;
        b.lines={{left,top,x-left,bottom-top},{x,top,right-x,y-top}};
        break;
    }
    return false;
}
static bool standaloneRow(const Block& b){
    const auto& s=b.ja;
    // Result headers also have to reject a following row when they are
    // already in the group list. OCR padding can mask the font-size change.
    return b.singleLine || s==textRules::memoryTitle || textRules::bookCaption(s) ||
           remainingCount(s) || s==L"必殺技" || s.ends_with(L"付与") ||
           s.starts_with(L"条件パーティ") || s==L"スキップ" || s==L"ボーナス一覧" ||
           s==L"挑戦" || s==L"1回引く" || s==L"10回引く" || s.contains(L"確定") ||
           s==L"SPが足りません" || s==L"通常攻撃" ||
           s.ends_with(L"獲得まで") || (s.starts_with(L"あと") && (s.ends_with(L"時間") || s.ends_with(L"日") || s.ends_with(L"周")));
}
// Some detectors return the sign and digits as a separate box. Require
// two close Japanese neighbours on the same baseline, not a table value.
static void joinInlineNumbers(Blocks& lines){
    for(auto& token:lines){
        auto s=std::wstring_view(token.ja);
        if(s.empty() || s.size()>7 || !token.ko.empty() || token.lines.size()>1 || token.clipped)continue;
        const bool sign=std::wstring_view(L"+-＋－−×").contains(s.front());
        const bool percent=s.ends_with(L'%') || s.ends_with(L'％');
        if(sign)s.remove_prefix(1);
        if(percent)s.remove_suffix(1);
        if(s.empty() || s.find_first_not_of(L"0123456789０１２３４５６７８９")!=s.npos)continue;
        auto r=token.box;
        Block *left=nullptr,*right=nullptr;
        for(auto& b:lines){
            auto p=b.box;
            int h=std::max(r.h,p.h);
            if(std::min(r.h,p.h)*2<h || abs(2*(p.y-r.y)+p.h-r.h)>h/2 ||
               b.clipped || b.singleLine || b.lines.size()>1 || !b.ko.empty() || !japanese(b.ja))continue;
            int before=r.x-p.right(),after=p.x-r.right();
            if(before>=-h/4 && before<=h/2 && (!left || p.right()>left->box.right()))left=&b;
            if(after>=-h/4 && after<=h/2 && (!right || p.x<right->box.x))right=&b;
        }
        if(!left || !right || left==right || left->ja.ends_with(L'。'))continue;
        if(!sign && !percent && !std::wstring_view(L"%％(（").contains(right->ja.front()))continue;
        left->ja+=token.ja+right->ja;
        left->box=united(united(left->box,r),right->box);
        left->lines={left->box};
        left->ruby.append_range(right->ruby);
        token.ja.clear();
        right->ja.clear();
    }
}

static void cardCaptions(Block& b,Rect v,bool unions,bool raid){
    auto fit=[&](int height){
        b.lines={b.box};
        b.clipped=b.singleLine=true;
        b.inkHeight=scaledInt(height,v.h,2160);
    };
    if(unions && inside(b.box,hudBox(v,1150,420,3050,2010))){
        // The portrait level and crossed swords are native. The two
        // power labels start in the same column, even on a scrolling list.
        if(b.ja.ends_with(L"マスター最高戦力") || b.ja.ends_with(L"ユニオン総戦力")){
            b.ja=b.ja.ends_with(L"マスター最高戦力")?L"マスター最高戦力":L"ユニオン総戦力";
            inset(b,v.x+scaledInt(1604,v.w,3840));
            fit(50);
        }else if(b.box.x<v.x+v.w*35/100 && japanese(b.ja)){
            fit(50);
            b.leading=true;
        }
    }
    if(!raid || !inside(b.box,hudBox(v,310,1440,1090,1960)))return;
    if(b.ja.starts_with(L"達成率") || b.ja.starts_with(L"逢成率")){
        // The much larger gold percentage shares the baseline. Its top
        // and right edges are not part of the small adjacent label.
        b.ja=L"達成率";
        b.box=hudBox(v,463,1550,659,1628);
        fit(50);
    }else if(b.ja==L"討伐祭")fit(82);
    else if(b.ja.starts_with(L"あと"))fit(48);
}
void arrangeUi(const Frame& f,Rect view,Blocks& lines){
    const bool unions=std::ranges::find(lines,L"ユニオンを探す",&Block::ja)!=lines.end();
    const bool raid=std::ranges::find(lines,L"リンクレイド",&Block::ja)!=lines.end();
    filterForeground(f,view,lines);
    // Only the inventory ornament is a false digit. Quantities elsewhere are real.
    const bool inventory=std::ranges::find(lines,L"入手順",&Block::ja)!=lines.end();
    const bool carousel=carouselLayout(lines,view);
    const bool mission=std::ranges::any_of(lines,[&](const Block& b){
        return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(L"ミッション");
    });
    const int divider=questDivider(f,view,lines);
    auto tab=hud::missionTab.pixels(view);
    auto chapter=hud::chapter.pixels(view);
    for(auto& b:lines){
        if(inside(b.box,chapter) && b.ja.starts_with(L"3章スタ")){
            b.ja=L"3章スタート";
            // Both links have a chevron immediately after the sixth glyph.
            b.box=b.box.y+b.box.h/2<view.y+view.h*53/100?hud::chapterTop.pixels(view):
                                                          hud::chapterBottom.pixels(view);
            b.lines={b.box};
            b.clipped=true;
        }
        headerArrowCaption(f,b,view);
        cardCaptions(b,view,unions,raid);
        statCaption(b,view);
        questRowCaption(f,b,view,divider,carousel);
        if(mission && b.box.x<view.x+view.w*45/1000 && b.box.right()>view.x+view.w*8/100 &&
           b.box.y>=view.y+view.h*12/100 && b.box.bottom()<=view.y+view.h*86/100){
            // Selected left-sidebar tab includes the glowing diamond star (x=1.8..4.8%).
            inset(b,view.x+scaledInt(192,view.w,3840));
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
            a.ja=std::move(joined);a.box=united(a.box,b.box);a.lines={a.box};
            a.ruby.append_range(b.ruby);b.ja.clear();break;
        }
    }
    std::ranges::sort(lines,{},[](auto& b){return std::pair{b.box.y+b.box.h/2,b.box.x};});
    // The translucent banner can fuse adjacent detection rows. Lay out the
    // whole description together while retaining its per-line erasure masks.
    if(gachaMenu(f,view)){
        auto heading=bannerHeading.pixels(view);
        for(auto& first:lines){
            if(!inside(first.box,heading) || !(first.ja.ends_with(L"フィー") || first.ja.ends_with(L"フィ")))continue;
            for(auto& second:lines){
                if(!inside(second.box,heading) || !second.ja.starts_with(L"チャーガチャ") ||
                   second.box.y<=first.box.y || second.box.y>first.box.bottom()+first.box.h/2)continue;
                if(first.ja.ends_with(L"フィ"))first.ja+=L'ー';
                first.ja+=second.ja;
                first.lines={first.box,second.box};
                first.ruby.append_range(second.ruby);
                first.box=united(first.box,second.box);
                first.clipped=true;
                second.ja.clear();
                break;
            }
        }
        auto band=bannerBody.pixels(view);
        Block description{BlockKind::Ui,{},L"",L""};
        for(auto& row:lines){
            // A lone kanji in the PU badge fails the ordinary UI-language
            // filter. Keep it independent of the description and its mask.
            if(row.ja.starts_with(L"PU率") && row.ja.size()>=5 && row.ja.size()<=7 &&
               (row.ja.ends_with(L'%') || row.ja.ends_with(L'％')) &&
               row.ja.find_first_not_of(L"0123456789",3)==row.ja.size()-1 &&
               inside(row.box,hud::questPower.pixels(view))){
                row.ko=L"픽업 "+row.ja.substr(3);
                row.clipped=row.singleLine=true;
                continue;
            }
            if(!row.ko.empty() || !japanese(row.ja) || !inside(row.box,band))continue;
            // A bright promo can obscure the beginning of this centered
            // line. Reflect the right edge to cover the missing prefix.
            if(row.ja.starts_with(L"スガチャは封入する")){
                int left=2*(view.x+scaledInt(1395,view.w,1920))-row.box.right();
                if(left<row.box.x && left>=band.x){
                    row.box.w+=row.box.x-left;
                    row.box.x=left;
                    row.ja=L"ボーナ"+row.ja;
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
    alignExchangeRows(f,view,lines);
    isolateCells(f,lines);
    Blocks groups;
    auto hud=SceneRouter::anchors(f,view);
    bool battle=hud==SceneKind::BattleCommand || hud==SceneKind::BattleAction;
    // Battle numbers can sit between two independently recovered buffs.
    if(!battle)joinInlineNumbers(lines);
    bool corridor=guideLayout(f,view)==GuideLayout::Corridor;
    for(auto& line:lines){
        if(line.ja.empty() || rejectOrFitStatus(f,line))continue;
        Rect r=line.box;
        if(!line.ko.empty() || guideRow(r,view)){groups.push_back(std::move(line));continue;}
        if(!cleanUiLine(line,1.f,view,battle))continue;
        if(line.lines.empty())line.lines.push_back(line.box);
        if(standaloneRow(line) || (battle && actionBanner(r,view)) ||
           (line.ja.contains(L"戦う使命") || line.ja.contains(textRules::bookTitle)) ||
           (corridor && inside(r,pickupBand.pixels(view)))){
            if(uiLabel(line.ja))groups.push_back(std::move(line));
            continue;
        }
        r=line.box;
        Block* match=nullptr;
        int best=INT_MAX;
        for(auto& g:groups){
            if(!g.ko.empty() || g.lines.empty() || standaloneRow(g))continue;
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
        match->ruby.append_range(line.ruby);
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
